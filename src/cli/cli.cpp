#include "cli/cli.h"

#include "infra/claude/accounts.h"
#include "domain/budgets.h"
#include "infra/claude/setup.h"
#include "cli/daemon.h"
#include "mcp/mcpserver.h"
#include "infra/paths.h"
#include "infra/claude/readings.h"
#include "app/report.h"
#include "infra/claude/scanner.h"
#include "infra/sqlite/store.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSqlQuery>
#include <QTextStream>
#include <cmath>

namespace Cli {
namespace {
QTextStream &out() {
    static QTextStream s(stdout);
    return s;
}
QTextStream &err() {
    static QTextStream s(stderr);
    return s;
}

int fail(const QString &message, bool json = false) {
    if (json)
        out() << QJsonDocument(QJsonObject{{"ok", false}, {"error", message}}).toJson(QJsonDocument::Compact)
              << Qt::endl;
    err() << "allot: " << message << Qt::endl;
    return 1;
}

void printJson(const QJsonObject &o) { out() << QJsonDocument(o).toJson(QJsonDocument::Indented) << Qt::flush; }

QString pct(double value) { return value < 0 ? QStringLiteral("–") : QString::number(value, 'f', 1) + "%"; }
// An estimate: marked with ~ when there is one.
QString est(double value) { return value < 0 ? QStringLiteral("–") : "~" + pct(value); }

QString when(qint64 ms) {
    return ms > 0 ? QDateTime::fromMSecsSinceEpoch(ms).toString("ddd HH:mm") : QStringLiteral("unknown");
}

// --account ID, or whoever this command runs as.
QString accountArg(const QStringList &args) {
    const qsizetype at = args.indexOf("--account");
    return at >= 0 && at + 1 < args.size() ? args.value(at + 1) : Accounts::load().forCommandLine();
}

QString projectPath(const QString &directory) { return Scanner::canonicalProject(QDir(directory).absolutePath()); }

QByteArray readStdin() {
    QFile in;
    if (!in.open(stdin, QIODevice::ReadOnly))
        return {};
    return in.readAll();
}

// Opens the store and budgets and builds the report; nullopt-style via ok.
struct Context {
    Store store;
    Budgets budgets;
    QString error;
    [[nodiscard]] bool ok() const { return store.ok() && error.isEmpty(); }
};

void usage() {
    out() << "allot – each project's share of your Claude plan\n\n"
             "Usage:\n"
             "  allot [open]                         Open the window\n"
             "  allot status [DIR] [--all] [--json] [--account ID]\n"
             "                                       Usage and budget for a project (default: here)\n"
             "  allot accounts [--json]              The Claude accounts and their plans\n"
             "  allot budget set DIR [--weekly N] [--session N] [--fable N]\n"
             "                                       Allot N% of the plan's weekly or 5-hour limit,\n"
             "                                       or of Fable's own weekly allowance\n"
             "  allot budget clear DIR               Remove a project's budget\n"
             "  allot budget list [--json]           Every budget\n"
             "  allot project rename DIR NAME        Show NAME for a project instead of its folder name\n"
             "  allot project rename DIR --clear     Go back to the folder name\n"
             "  allot project merge FROM INTO        Count FROM's usage, history and budget under INTO\n"
             "                                       (INTO's budget wins when both have one)\n"
             "  allot project unmerge FROM           Split FROM back out\n"
             "  allot project list [--json]          Every name and merge\n"
             "  allot scan [--json]                  Read new transcript lines now\n"
             "  allot calibration [--check] [--json] [--account ID]\n"
             "                                       How the percentages are estimated; --check tests\n"
             "                                       them against the limits the account actually hit\n"
             "  allot claude setup [--replace-statusline]\n"
             "                                       Register the MCP server, hook, and status line\n"
             "  allot claude remove                  Undo claude setup\n"
             "  allot bar install | remove           Put allot's widget on the Omarchy bar, or take it off\n"
             "  allot claude status [--json]         Whether Claude Code is connected\n"
             "  allot daemon                         Background service (systemctl --user enable --now allot)\n\n"
             "Run by Claude Code, not by hand:\n"
             "  allot statusline                     Status line: records the plan's readings\n"
             "  allot hook                           UserPromptSubmit hook: blocks prompts over budget\n"
             "  allot mcp                            MCP server with the budget tools and skill\n"
          << Qt::flush;
}

void printProject(const ProjectUsage &p, bool session) {
    out() << p.name << "  " << p.path << "\n";
    for (const auto &[label, u] : {std::pair<const char *, const WindowUsage *>{"weekly ", &p.weekly},
                                   {"session", &p.session},
                                   {"fable  ", &p.fable}}) {
        if (u == &p.fable && u->tokens.total() == 0 && u->budget < 0)
            continue;
        if (u == &p.session && !session && u->budget < 0)
            continue;
        out() << "  " << label << "  " << est(u->percent) << " of plan";
        if (u->budget >= 0)
            out() << " · budget " << pct(u->budget) << "  " << u->state();
        out() << "\n";
    }
    const Tokens &t = p.weekly.tokens;
    out() << "  this week " << tokens(t.output) << " out · " << tokens(t.input) << " in · "
          << tokens(t.cacheWrite5m + t.cacheWrite1h) << " cache write · " << tokens(t.cacheRead) << " cache read\n";
}

void printPlan(const Report &r) {
    out() << "Account   " << r.account.label << (r.account.plan.isEmpty() ? QString() : " (" + r.account.plan + ")")
          << "\n";
    out() << "Plan      weekly " << pct(r.weekly.current) << " (resets " << when(r.weekly.resetsAt) << ")";
    if (r.session.shown())
        out() << "   session " << pct(r.session.current) << " (resets " << when(r.session.resetsAt) << ")";
    if (r.fable.known)
        out() << "   fable " << pct(r.fable.current) << " (resets " << when(r.fable.resetsAt) << ")";
    out() << "\n";
    for (const WindowState *w : r.windows()) {
        if ((w == &r.fable && !w->known) || (w == &r.session && !w->shown()))
            continue;
        out() << "          " << w->window << ": ";
        if (!w->known)
            out() << "no readings yet; run `allot claude setup` and use Claude Code\n";
        else if (w->fit.calibrated)
            out() << "calibrated from " << w->fit.intervals << " steps, ±" << QString::number(w->fit.rmse, 'f', 1)
                  << " pts · elsewhere " << pct(w->elsewhere) << "\n";
        else
            out() << "calibrating (" << w->fit.intervals << "/" << Calibration::MinimumIntervals
                  << " steps); split by API price ratios\n";
    }
}

int status(const QStringList &args) {
    const bool json = args.contains("--json");
    const bool all = args.contains("--all");
    QString directory = QDir::currentPath();
    for (int i = 0; i < args.size(); ++i) {
        if (args[i] == "--account")
            ++i;
        else if (!args[i].startsWith("--"))
            directory = args[i];
    }
    Context c;
    if (!c.store.ok())
        return fail(c.store.error(), json);
    if (!c.budgets.load(&c.error))
        return fail(c.error, json);
    Scanner(c.store, Paths::claudeProjects()).scanAll();
    Readings::importOmarchy(c.store, Accounts::load().primary());
    const Report r = Reports::build(c.store, c.budgets, QDateTime::currentMSecsSinceEpoch(), accountArg(args));
    if (all) {
        if (json) {
            printJson(r.toJson());
            return 0;
        }
        printPlan(r);
        for (const auto &p : r.projects) {
            if (p.weekly.tokens.total() == 0 && p.weekly.budget < 0 && p.session.budget < 0 && p.fable.budget < 0)
                continue;
            out() << "\n";
            printProject(p, r.session.shown());
        }
        out() << Qt::flush;
        return 0;
    }
    const ProjectUsage *p = r.find(QDir(directory).absolutePath());
    if (json) {
        printJson({{"directory", QDir(directory).absolutePath()},
                   {"account", r.account.toJson()},
                   {"project", p ? Report::projectJson(*p) : QJsonValue()},
                   {"weekly", Report::windowJson(r.weekly)},
                   {"session", Report::windowJson(r.session)},
                   {"fable", Report::windowJson(r.fable)}});
        return 0;
    }
    printPlan(r);
    out() << "\n";
    if (p)
        printProject(*p, r.session.shown());
    else
        out() << "No Claude Code usage recorded under " << QDir(directory).absolutePath() << " yet.\n";
    out() << Qt::flush;
    return 0;
}

int budget(const QStringList &args) {
    const bool json = args.contains("--json");
    const QString action = args.value(0);
    Budgets budgets;
    QString error;
    if (!budgets.load(&error))
        return fail(error, json);

    if (action == "list") {
        if (json) {
            printJson({{"projects", budgets.toJson().value("projects").toObject()}});
        } else {
            const auto all = budgets.all();
            if (all.isEmpty())
                out() << "No budgets. Set one with `allot budget set DIR --weekly N`.\n";
            for (auto it = all.begin(); it != all.end(); ++it)
                out() << it.key() << "  weekly " << pct(it->weekly) << "  session " << pct(it->session) << "  fable "
                      << pct(it->fable) << "\n";
            out() << Qt::flush;
        }
        return 0;
    }

    if (args.size() < 2 || args.value(1).startsWith("--"))
        return fail("Name the project directory: allot budget " + action + " DIR", json);
    const QString project = projectPath(args.value(1));

    if (action == "clear") {
        budgets.clear(project);
    } else if (action == "set") {
        if (budgets.merges().contains(project))
            return fail(project + " is merged into " + budgets.resolve(project) + "; set the budget there", json);
        Budget b = budgets.get(project);
        bool any = false;
        for (const auto &[flag, field] :
             {std::pair<QString, double *>{"--weekly", &b.weekly}, {"--session", &b.session}, {"--fable", &b.fable}}) {
            const qsizetype at = args.indexOf(flag);
            if (at < 0)
                continue;
            bool ok = false;
            const double value = args.value(at + 1).toDouble(&ok);
            if (!ok || value <= 0 || value > 100)
                return fail(flag + " takes a percentage of the plan, above 0 and at most 100", json);
            *field = value;
            any = true;
        }
        if (!any)
            return fail("Give --weekly N, --session N, --fable N, or a mix", json);
        budgets.set(project, b);
    } else {
        return fail("Unknown budget action " + action + "; use set, clear, or list", json);
    }
    if (!budgets.save(&error))
        return fail(error, json);
    const Budget b = budgets.get(project);
    if (json)
        printJson({{"ok", true},
                   {"project", project},
                   {"weekly", b.weekly < 0 ? QJsonValue() : QJsonValue(b.weekly)},
                   {"session", b.session < 0 ? QJsonValue() : QJsonValue(b.session)},
                   {"fable", b.fable < 0 ? QJsonValue() : QJsonValue(b.fable)}});
    else if (b.isSet())
        out() << project << "  weekly " << pct(b.weekly) << "  session " << pct(b.session) << "  fable " << pct(b.fable)
              << Qt::endl;
    else
        out() << project << "  no budget" << Qt::endl;
    return 0;
}

int project(const QStringList &args) {
    const bool json = args.contains("--json");
    const QString action = args.value(0);
    Budgets budgets;
    QString error;
    if (!budgets.load(&error))
        return fail(error, json);

    if (action == "list") {
        if (json) {
            const QJsonObject all = budgets.toJson();
            printJson({{"names", all.value("names").toObject()}, {"merges", all.value("merges").toObject()}});
            return 0;
        }
        const auto names = budgets.names();
        const auto merges = budgets.merges();
        if (names.isEmpty() && merges.isEmpty())
            out() << "No names or merges. Try `allot project rename DIR NAME` or `allot project merge FROM INTO`.\n";
        QStringList keys = names.keys();
        keys.sort();
        for (const QString &path : keys)
            out() << path << "  named " << names.value(path) << "\n";
        keys = merges.keys();
        keys.sort();
        for (const QString &path : keys)
            out() << path << "  merged into " << merges.value(path) << "\n";
        out() << Qt::flush;
        return 0;
    }

    QStringList operands;
    for (const QString &arg : args.mid(1))
        if (arg != "--json" && arg != "--clear")
            operands << arg;
    const bool clear = args.contains("--clear");

    if (action == "rename") {
        if (operands.isEmpty())
            return fail("Name the project directory: allot project rename DIR NAME", json);
        const QString dir = projectPath(operands.value(0));
        if (clear == (operands.size() > 1) || operands.size() > 2)
            return fail(clear ? "--clear takes no name: allot project rename DIR --clear"
                              : "Give the new name: allot project rename DIR NAME (or --clear)",
                        json);
        if (budgets.merges().contains(dir))
            return fail(dir + " is merged into " + budgets.resolve(dir) + "; rename that project instead", json);
        const QString name = clear ? QString() : operands.value(1).trimmed();
        if (!clear && name.isEmpty())
            return fail("The name can't be empty; use --clear to go back to the folder name", json);
        budgets.setName(dir, name);
        if (!budgets.save(&error))
            return fail(error, json);
        const QString shown = name.isEmpty() ? Reports::displayName(dir) : name;
        if (json)
            printJson({{"ok", true},
                       {"project", dir},
                       {"name", name.isEmpty() ? QJsonValue() : QJsonValue(name)},
                       {"displayName", shown}});
        else
            out() << dir << "  " << (name.isEmpty() ? "now named by its folder: " : "named ") << shown << Qt::endl;
        return 0;
    }

    if (action == "merge") {
        if (operands.size() != 2)
            return fail("Name both projects: allot project merge FROM INTO", json);
        const QString from = projectPath(operands.value(0));
        const QString into = projectPath(operands.value(1));
        const bool bothBudgeted = budgets.get(from).isSet() && budgets.effective(into).isSet();
        if (!budgets.merge(from, into, &error))
            return fail(error, json);
        if (!budgets.save(&error))
            return fail(error, json);
        const QString root = budgets.resolve(into);
        // Whose entry governs now: the target's own, or the one that joined it first.
        const QString governs = budgets.governing(root);
        const QString note =
            bothBudgeted
                ? QStringLiteral(
                      "Both projects had budgets: %1's budget applies, and %2's is kept and returns if you unmerge.")
                      .arg(governs, from)
                : QString();
        if (json)
            printJson({{"ok", true},
                       {"from", from},
                       {"into", into},
                       {"project", root},
                       {"bothHadBudgets", bothBudgeted},
                       {"budgetFrom", governs.isEmpty() ? QJsonValue() : QJsonValue(governs)},
                       {"note", note.isEmpty() ? QJsonValue() : QJsonValue(note)}});
        else
            out() << from << "  merged into " << into << (root != into ? " (counted under " + root + ")" : QString())
                  << (note.isEmpty() ? QString() : "\n" + note) << Qt::endl;
        return 0;
    }

    if (action == "unmerge") {
        if (operands.size() != 1)
            return fail("Name the merged project: allot project unmerge FROM", json);
        const QString from = projectPath(operands.value(0));
        if (!budgets.merges().contains(from))
            return fail(from + " isn't merged into another project", json);
        const QString into = budgets.merges().value(from);
        budgets.unmerge(from);
        if (!budgets.save(&error))
            return fail(error, json);
        if (json)
            printJson({{"ok", true}, {"from", from}, {"was", into}});
        else
            out() << from << "  split from " << into << Qt::endl;
        return 0;
    }
    return fail("Unknown project action " + action + "; use rename, merge, unmerge, or list", json);
}

int scan(const QStringList &args) {
    const bool json = args.contains("--json");
    Store store;
    if (!store.ok())
        return fail(store.error(), json);
    const ScanResult r = Scanner(store, Paths::claudeProjects()).scanAll([&](qint64 done, qint64 total) {
        if (!json && total > 0)
            err() << "\rScanning transcripts "
                  << static_cast<int>(100.0 * static_cast<double>(done) / static_cast<double>(total)) << "%"
                  << Qt::flush;
    });
    if (!json)
        err() << "\r" << Qt::flush;
    if (json)
        printJson({{"ok", true}, {"files", r.files}, {"bytes", r.bytes}, {"messages", r.messages}});
    else
        out() << "Read " << r.files << " transcripts, " << r.messages << " responses" << Qt::endl;
    return 0;
}

// Leave-one-out against every long rise of the official percentage: each
// window from its start to a "you've hit your limit" message, and the
// current window from its start to now.
int calibrationCheck(Store &store, const QString &account, bool json) {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QJsonArray windows;
    for (const QString window : {"weekly", "session", "fable"}) {
        QVector<Reading> readings;
        QVector<Sample> samples;
        Reports::calibrationData(store, account, window, now, &readings, &samples);
        const auto checks = Calibration::crossValidate(readings, samples, 1.0, 1.0);
        QJsonArray rows;
        if (!json && !checks.isEmpty())
            out() << window << "\n";
        for (const auto &c : checks) {
            const QString from = QDateTime::fromMSecsSinceEpoch(c.step.from).toString("MMM d HH:mm");
            const QString to = QDateTime::fromMSecsSinceEpoch(c.step.to).toString("MMM d HH:mm");
            rows.append(QJsonObject{{"from", QDateTime::fromMSecsSinceEpoch(c.step.from).toUTC().toString(Qt::ISODate)},
                                    {"to", QDateTime::fromMSecsSinceEpoch(c.step.to).toUTC().toString(Qt::ISODate)},
                                    {"official", c.step.delta},
                                    {"predicted", c.predicted < 0 ? QJsonValue() : QJsonValue(c.predicted)},
                                    {"trainedOn", c.trainedOn}});
            if (!json) {
                out() << "  " << from.leftJustified(13) << "→ " << to.leftJustified(13) << " official +"
                      << QString::number(c.step.delta, 'f', 1).rightJustified(5) << "   predicted ";
                if (c.predicted < 0)
                    out() << "  –   (no other steps this window)\n";
                else
                    out() << "+" << QString::number(c.predicted, 'f', 1).rightJustified(5) << "   off by "
                          << QString::number(c.predicted - c.step.delta, 'f', 1) << " pts, from " << c.trainedOn
                          << " other steps\n";
            }
        }
        windows.append(QJsonObject{{"window", window}, {"checks", rows}});
    }
    if (json)
        printJson({{"account", account}, {"windows", windows}});
    else
        out() << Qt::flush;
    return 0;
}

int accounts(const QStringList &args) {
    const Accounts a = Accounts::load();
    if (args.contains("--json")) {
        QJsonArray list;
        for (const auto &account : a.all()) {
            QJsonObject o = account.toJson();
            o.insert("active", account.id == a.active());
            list.append(o);
        }
        printJson({{"accounts", list}, {"active", a.active()}});
        return 0;
    }
    for (const auto &account : a.all())
        out() << (account.id == a.active() ? "* " : "  ") << account.id.leftJustified(8)
              << account.label.leftJustified(10) << account.plan << "\n";
    out() << Qt::flush;
    return 0;
}

int calibration(const QStringList &args) {
    Context c;
    if (!c.store.ok())
        return fail(c.store.error(), args.contains("--json"));
    c.budgets.load();
    Readings::importOmarchy(c.store, Accounts::load().primary());
    const QString account = accountArg(args);
    if (args.contains("--check"))
        return calibrationCheck(c.store, account, args.contains("--json"));
    const Report r = Reports::build(c.store, c.budgets, QDateTime::currentMSecsSinceEpoch(), account, true);
    if (args.contains("--json")) {
        printJson(
            {{"weekly", r.weekly.fit.toJson()}, {"session", r.session.fit.toJson()}, {"fable", r.fable.fit.toJson()}});
        return 0;
    }
    for (const WindowState *w : r.windows()) {
        out() << w->window << ": " << (w->fit.calibrated ? "calibrated" : "calibrating") << ", " << w->fit.intervals
              << " steps, " << w->fit.outliers << " from elsewhere, ±" << QString::number(w->fit.rmse, 'f', 2)
              << " pts\n";
        for (auto it = w->fit.perUnit.begin(); it != w->fit.perUnit.end(); ++it) {
            if (w->fit.calibrated)
                out() << "  " << it.key() << ": 1M output tokens ≈ " << pct(it.value() * 5e6) << " of the plan\n";
            else
                out() << "  " << it.key() << ": price ratio " << it.value() << "\n";
        }
    }
    out() << Qt::flush;
    return 0;
}

// The project of a Claude Code session: its transcript's folder names it
// exactly; the working directory is the fallback.
const ProjectUsage *sessionProject(const Report &r, const QJsonObject &input) {
    const ProjectUsage *p = nullptr;
    const QString projectDir = input.value("workspace").toObject().value("project_dir").toString();
    for (const QString &dir : {projectDir, input.value("cwd").toString(),
                               input.value("workspace").toObject().value("current_dir").toString()})
        if (!p && !dir.isEmpty())
            p = r.find(Scanner::canonicalProject(dir));
    return p;
}

int statusLine() {
    const QJsonObject input = QJsonDocument::fromJson(readStdin()).object();
    Store store;
    if (!store.ok()) {
        out() << "allot: " << store.error() << Qt::endl;
        return 0;
    }
    const QString transcript = input.value("transcript_path").toString();
    Scanner scanner(store, Paths::claudeProjects());
    if (!transcript.isEmpty())
        scanner.scanFile(transcript);

    // The status line runs with the session's CLAUDE_CONFIG_DIR, so this is
    // the account whose plan the numbers describe.
    const QString session = input.value("session_id").toString();
    const QString account = Accounts::load().current();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    Reports::recordSession(store, session, account, now);
    // The numbers are the headers of this session's last response, so they
    // are dated by that response, not by now: an idle session keeps showing
    // what was true when it last spoke.
    qint64 spoke = 0;
    QSqlQuery last(store.db());
    last.prepare("SELECT MAX(ts) FROM messages WHERE session = ?");
    last.addBindValue(session);
    if (last.exec() && last.next())
        spoke = last.value(0).toLongLong();
    QVector<Reading> readings = Readings::fromStatusLine(input, spoke > 0 ? std::min(spoke, now) : now);
    for (auto &reading : readings)
        reading.account = account;
    Readings::record(store, readings);

    Budgets budgets;
    budgets.load();
    const Report r = Reports::build(store, budgets, now, account);
    const ProjectUsage *p = sessionProject(r, input);

    // ANSI: the dim parts recede, and the project's state colors its numbers.
    const QString dim = "\033[2m";
    const QString reset = "\033[0m";
    QString line = dim + "allot" + reset + " ";
    if (p) {
        const QString color = p->state() == "over" ? "\033[31m" : p->state() == "near" ? "\033[33m" : "";
        const auto part = [&](const WindowUsage &u, const char *label) {
            QString s = color + est(u.percent) + reset;
            if (u.budget >= 0)
                s += dim + "/" + pct(u.budget) + reset;
            return s + dim + " " + label + reset;
        };
        line += p->name + " " + part(p->weekly, "wk");
        if (r.session.shown() || p->session.budget >= 0)
            line += "  " + part(p->session, "5h");
        // Fable's allowance only shows where it's budgeted; it would crowd
        // every other project's line.
        if (p->fable.budget >= 0)
            line += "  " + part(p->fable, "fable");
    }
    if (r.weekly.current >= 0)
        line += dim + "  · plan " + pct(r.weekly.current) + " wk"
                + (r.session.shown() ? " " + pct(r.session.current) + " 5h" : QString())
                + (r.fable.known ? " " + pct(r.fable.current) + " fable" : QString()) + reset;
    out() << line << Qt::endl;
    return 0;
}

int hook() {
    // Never stop someone's work because allot itself broke: any failure here
    // lets the prompt through.
    const QJsonObject input = QJsonDocument::fromJson(readStdin()).object();
    Store store;
    if (!store.ok())
        return 0;
    const QString transcript = input.value("transcript_path").toString();
    if (!transcript.isEmpty())
        Scanner(store, Paths::claudeProjects()).scanFile(transcript);
    Budgets budgets;
    if (!budgets.load())
        return 0;
    // Budgets are held against the plan of the account this session runs as.
    const QString account = Accounts::load().current();
    Reports::recordSession(store, input.value("session_id").toString(), account, QDateTime::currentMSecsSinceEpoch());
    const Report r = Reports::build(store, budgets, QDateTime::currentMSecsSinceEpoch(), account);
    const ProjectUsage *p = sessionProject(r, input);
    if (!p)
        return 0;

    QStringList over;
    QStringList near;
    for (const auto &[u, label] : {std::pair<const WindowUsage *, QString>{&p->weekly, "weekly"},
                                   {&p->session, "5-hour session"},
                                   {&p->fable, "Fable weekly"}}) {
        const QString line =
            QStringLiteral("%1 of the plan's %2 limit used, budget %3").arg(est(u->percent), label, pct(u->budget));
        if (u->state() == "over")
            over << line;
        else if (u->state() == "near")
            near << line;
    }
    if (!over.isEmpty()) {
        const QString reason = QStringLiteral("allot: %1 is over its budget (%2). Raise it in the allot app or with "
                                              "`allot budget set %3 --weekly N`.")
                                   .arg(p->name, over.join("; "), p->path);
        out() << QJsonDocument(QJsonObject{{"decision", "block"}, {"reason", reason}}).toJson(QJsonDocument::Compact)
              << Qt::endl;
        return 0;
    }
    if (!near.isEmpty()) {
        const QString context = QStringLiteral("allot: this project (%1) is near its budget: %2. Prefer the cheaper "
                                               "approach and tell the user before large work.")
                                    .arg(p->name, near.join("; "));
        out() << QJsonDocument(QJsonObject{{"hookSpecificOutput", QJsonObject{{"hookEventName", "UserPromptSubmit"},
                                                                              {"additionalContext", context}}}})
                     .toJson(QJsonDocument::Compact)
              << Qt::endl;
    }
    return 0;
}

// The bar widget ships in the package (/usr/share/allot/omarchy-plugin);
// the shell only loads plugins from ~/.config/omarchy/plugins, so install
// links it there (pacman keeps owning and updating the files) and asks
// Omarchy to put it on the bar beside its Agents icon.
int barCommand(const QStringList &args) {
    const bool json = args.contains("--json");
    const QString action = args.value(0);
    const QString source = qEnvironmentVariableIsEmpty("ALLOT_PLUGIN_SOURCE")
                               ? QStringLiteral("/usr/share/allot/omarchy-plugin")
                               : qEnvironmentVariable("ALLOT_PLUGIN_SOURCE");
    const QString configHome = qEnvironmentVariableIsEmpty("XDG_CONFIG_HOME") ? QDir::homePath() + "/.config"
                                                                              : qEnvironmentVariable("XDG_CONFIG_HOME");
    const QString link = configHome + "/omarchy/plugins/allot.bar";
    const auto run = [](const QString &program, const QStringList &arguments, QString *output) {
        QProcess p;
        p.start(program, arguments);
        const bool ok = p.waitForFinished(20000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
        *output = QString::fromUtf8(p.readAllStandardOutput() + p.readAllStandardError()).trimmed();
        return ok;
    };
    QString output;
    if (action == "install") {
        if (!QFileInfo::exists(source + "/manifest.json"))
            return fail("The bar widget isn't installed at " + source + "; reinstall the allot package", json);
        const QFileInfo existing(link);
        bool reinstall = false;
        if (existing.isSymLink()) {
            if (existing.symLinkTarget() != QFileInfo(source).absoluteFilePath())
                return fail(link + " already links somewhere else; remove it first", json);
            reinstall = true;
        } else if (existing.exists()) {
            return fail(link + " already exists and isn't allot's link; remove it first", json);
        } else {
            QDir().mkpath(QFileInfo(link).absolutePath());
            if (!QFile::link(source, link))
                return fail("Can't create " + link, json);
        }
        // The shell keeps a plugin's QML from when it first loaded it, and
        // a package upgrade replaces the files behind the link without
        // telling it, so loading a new version takes a shell restart.
        if (reinstall)
            run("omarchy-restart-shell", {}, &output);
        else
            run("omarchy-shell", {"shell", "rescanPlugins"}, &output);
        if (!run("omarchy-plugin-enable", {"allot.bar", "--after", "omarchy.agents"}, &output)
            && !run("omarchy-plugin-enable", {"allot.bar", "--section", "right"}, &output))
            return fail("Omarchy didn't add the widget to the bar: " + output, json);
    } else if (action == "remove") {
        run("omarchy-plugin-disable", {"allot.bar"}, &output);
        if (QFileInfo(link).isSymLink() && !QFile::remove(link))
            return fail("Can't remove " + link, json);
        run("omarchy-shell", {"shell", "rescanPlugins"}, &output);
    } else {
        return fail("Use allot bar install or allot bar remove", json);
    }
    if (json)
        printJson({{"ok", true}, {"link", link}});
    else
        out() << (action == "install" ? "allot is on the bar, next to Agents." : "Removed allot from the bar.")
              << Qt::endl;
    return 0;
}

int claude(const QStringList &args) {
    const bool json = args.contains("--json");
    const QString action = args.value(0, "status");
    if (action == "status") {
        const ClaudeSetup::Status s = ClaudeSetup::status();
        if (json) {
            printJson(s.toJson());
        } else {
            out() << "MCP server   " << (s.mcp ? "registered (user scope)" : "not registered") << "\n"
                  << "Budget hook  " << (s.hook ? "installed" : "not installed") << "\n"
                  << "Status line  "
                  << (s.statusLine                  ? "allot"
                      : s.otherStatusLine.isEmpty() ? "none"
                                                    : "another: " + s.otherStatusLine)
                  << "\n"
                  << Qt::flush;
        }
        return s.connected() ? 0 : 1;
    }
    QString error;
    QStringList done;
    bool ok = false;
    if (action == "setup")
        ok = ClaudeSetup::setup(QCoreApplication::applicationFilePath(), args.contains("--replace-statusline"), &error,
                                &done);
    else if (action == "remove")
        ok = ClaudeSetup::remove(&error, &done);
    else
        return fail("Unknown claude action " + action + "; use setup, remove, or status", json);
    if (!ok)
        return fail(error, json);
    if (json)
        printJson({{"ok", true}, {"done", QJsonArray::fromStringList(done)}});
    else
        out() << (done.isEmpty() ? QStringLiteral("Already done.") : done.join("\n")) << Qt::endl;
    return 0;
}
}

QString tokens(qint64 count) {
    const auto n = static_cast<double>(count);
    if (n >= 1e9)
        return QString::number(n / 1e9, 'f', 1) + "B";
    if (n >= 1e6)
        return QString::number(n / 1e6, 'f', 1) + "M";
    if (n >= 1e3)
        return QString::number(n / 1e3, 'f', 0) + "K";
    return QString::number(count);
}

bool handles(const QStringList &args) {
    static const QStringList commands{"status",     "accounts", "budget", "project",  "scan",   "calibration",
                                      "statusline", "hook",     "mcp",    "bar",      "daemon", "claude",
                                      "help",       "--help",   "-h",     "--version"};
    return !args.isEmpty() && commands.contains(args.first());
}

int run(const QStringList &args) {
    const QString command = args.value(0);
    const QStringList rest = args.mid(1);
    if (command == "status")
        return status(rest);
    if (command == "budget")
        return budget(rest);
    if (command == "project")
        return project(rest);
    if (command == "scan")
        return scan(rest);
    if (command == "calibration")
        return calibration(rest);
    if (command == "accounts")
        return accounts(rest);
    if (command == "statusline")
        return statusLine();
    if (command == "hook")
        return hook();
    if (command == "mcp")
        return McpServer(QDir::currentPath()).run();
    if (command == "claude")
        return claude(rest);
    if (command == "bar")
        return barCommand(rest);
    if (command == "--version") {
        out() << "allot " << QCoreApplication::applicationVersion() << Qt::endl;
        return 0;
    }
    if (command == "daemon") {
        Daemon daemon;
        daemon.start();
        return QCoreApplication::exec();
    }
    usage();
    return command == "help" || command == "--help" || command == "-h" ? 0 : 1;
}
}
