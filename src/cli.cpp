#include "cli.h"

#include "budgets.h"
#include "claudesetup.h"
#include "daemon.h"
#include "mcpserver.h"
#include "paths.h"
#include "readings.h"
#include "report.h"
#include "scanner.h"
#include "store.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTextStream>
#include <cmath>

namespace Cli {
namespace {
QTextStream &out() { static QTextStream s(stdout); return s; }
QTextStream &err() { static QTextStream s(stderr); return s; }

int fail(const QString &message, bool json = false) {
    if (json)
        out() << QJsonDocument(QJsonObject{{"ok", false}, {"error", message}}).toJson(QJsonDocument::Compact) << Qt::endl;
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

QString projectPath(const QString &directory) {
    return Scanner::canonicalProject(QDir(directory).absolutePath());
}

QByteArray readStdin() {
    QFile in;
    in.open(stdin, QIODevice::ReadOnly);
    return in.readAll();
}

// Opens the store and budgets and builds the report; nullopt-style via ok.
struct Context {
    Store store;
    Budgets budgets;
    QString error;
    bool ok() const { return store.ok() && error.isEmpty(); }
};

void usage() {
    out() << "allot – each project's share of your Claude plan\n\n"
             "Usage:\n"
             "  allot [open]                         Open the window\n"
             "  allot status [DIR] [--all] [--json]  Usage and budget for a project (default: here)\n"
             "  allot budget set DIR [--weekly N] [--session N] [--fable N]\n"
             "                                       Allot N% of the plan's weekly or 5-hour limit,\n"
             "                                       or of Fable's own weekly allowance\n"
             "  allot budget clear DIR               Remove a project's budget\n"
             "  allot budget list [--json]           Every budget\n"
             "  allot scan [--json]                  Read new transcript lines now\n"
             "  allot calibration [--json]           How the percentages are being estimated\n"
             "  allot claude setup [--replace-statusline]\n"
             "                                       Register the MCP server, hook, and status line\n"
             "  allot claude remove                  Undo claude setup\n"
             "  allot claude status [--json]         Whether Claude Code is connected\n"
             "  allot daemon                         Background service (systemctl --user enable --now allot)\n\n"
             "Run by Claude Code, not by hand:\n"
             "  allot statusline                     Status line: records the plan's readings\n"
             "  allot hook                           UserPromptSubmit hook: blocks prompts over budget\n"
             "  allot mcp                            MCP server with the budget tools and skill\n"
          << Qt::flush;
}

void printProject(const ProjectUsage &p) {
    out() << p.name << "  " << p.path << "\n";
    for (const auto &[label, u] : {std::pair<const char *, const WindowUsage *>{"weekly ", &p.weekly},
                                   {"session", &p.session}, {"fable  ", &p.fable}}) {
        if (u == &p.fable && u->tokens.total() == 0 && u->budget < 0)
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
    out() << "Plan      weekly " << pct(r.weekly.current) << " (resets " << when(r.weekly.resetsAt) << ")   session "
          << pct(r.session.current) << " (resets " << when(r.session.resetsAt) << ")";
    if (r.fable.known)
        out() << "   fable " << pct(r.fable.current) << " (resets " << when(r.fable.resetsAt) << ")";
    out() << "\n";
    for (const WindowState *w : r.windows()) {
        if (w == &r.fable && !w->known)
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
    const bool json = args.contains("--json"), all = args.contains("--all");
    QString directory = QDir::currentPath();
    for (const auto &a : args)
        if (!a.startsWith("--"))
            directory = a;
    Context c;
    if (!c.store.ok())
        return fail(c.store.error(), json);
    if (!c.budgets.load(&c.error))
        return fail(c.error, json);
    Scanner(c.store, Paths::claudeProjects()).scanAll();
    Readings::importOmarchy(c.store);
    const Report r = Reports::build(c.store, c.budgets, QDateTime::currentMSecsSinceEpoch());
    if (all) {
        if (json)
            printJson(r.toJson());
        else {
            printPlan(r);
            for (const auto &p : r.projects) {
                if (p.weekly.tokens.total() == 0 && p.weekly.budget < 0 && p.session.budget < 0 && p.fable.budget < 0)
                    continue;
                out() << "\n";
                printProject(p);
            }
            out() << Qt::flush;
        }
        return 0;
    }
    const ProjectUsage *p = r.find(QDir(directory).absolutePath());
    if (json) {
        printJson({{"directory", QDir(directory).absolutePath()}, {"project", p ? Report::projectJson(*p) : QJsonValue()},
                   {"weekly", Report::windowJson(r.weekly)}, {"session", Report::windowJson(r.session)},
                   {"fable", Report::windowJson(r.fable)}});
        return 0;
    }
    printPlan(r);
    out() << "\n";
    if (p)
        printProject(*p);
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
            printJson(budgets.toJson());
        } else {
            const auto all = budgets.all();
            if (all.isEmpty())
                out() << "No budgets. Set one with `allot budget set DIR --weekly N`.\n";
            for (auto it = all.begin(); it != all.end(); ++it)
                out() << it.key() << "  weekly " << pct(it->weekly) << "  session " << pct(it->session)
                      << "  fable " << pct(it->fable) << "\n";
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
        Budget b = budgets.get(project);
        bool any = false;
        for (const auto &[flag, field] : {std::pair<QString, double *>{"--weekly", &b.weekly}, {"--session", &b.session},
                                                       {"--fable", &b.fable}}) {
            const int at = args.indexOf(flag);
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
        printJson({{"ok", true}, {"project", project},
                   {"weekly", b.weekly < 0 ? QJsonValue() : QJsonValue(b.weekly)},
                   {"session", b.session < 0 ? QJsonValue() : QJsonValue(b.session)},
                   {"fable", b.fable < 0 ? QJsonValue() : QJsonValue(b.fable)}});
    else if (b.isSet())
        out() << project << "  weekly " << pct(b.weekly) << "  session " << pct(b.session) << "  fable "
              << pct(b.fable) << Qt::endl;
    else
        out() << project << "  no budget" << Qt::endl;
    return 0;
}

int scan(const QStringList &args) {
    const bool json = args.contains("--json");
    Store store;
    if (!store.ok())
        return fail(store.error(), json);
    const ScanResult r = Scanner(store, Paths::claudeProjects()).scanAll([&](qint64 done, qint64 total) {
        if (!json && total > 0)
            err() << "\rScanning transcripts " << int(100.0 * double(done) / double(total)) << "%" << Qt::flush;
    });
    if (!json)
        err() << "\r" << Qt::flush;
    if (json)
        printJson({{"ok", true}, {"files", r.files}, {"bytes", r.bytes}, {"messages", r.messages}});
    else
        out() << "Read " << r.files << " transcripts, " << r.messages << " responses" << Qt::endl;
    return 0;
}

int calibration(const QStringList &args) {
    Context c;
    if (!c.store.ok())
        return fail(c.store.error(), args.contains("--json"));
    c.budgets.load();
    Readings::importOmarchy(c.store);
    const Report r = Reports::build(c.store, c.budgets, QDateTime::currentMSecsSinceEpoch(), true);
    if (args.contains("--json")) {
        printJson({{"weekly", r.weekly.fit.toJson()}, {"session", r.session.fit.toJson()}, {"fable", r.fable.fit.toJson()}});
        return 0;
    }
    for (const WindowState *w : r.windows()) {
        out() << w->window << ": " << (w->fit.calibrated ? "calibrated" : "calibrating") << ", " << w->fit.intervals
              << " steps, " << w->fit.outliers << " from elsewhere, ±" << QString::number(w->fit.rmse, 'f', 2) << " pts\n";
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
    Readings::record(store, Readings::fromStatusLine(input, QDateTime::currentMSecsSinceEpoch()));
    const QString transcript = input.value("transcript_path").toString();
    Scanner scanner(store, Paths::claudeProjects());
    if (!transcript.isEmpty())
        scanner.scanFile(transcript);
    Budgets budgets;
    budgets.load();
    const Report r = Reports::build(store, budgets, QDateTime::currentMSecsSinceEpoch());
    const ProjectUsage *p = sessionProject(r, input);

    // ANSI: the dim parts recede, and the project's state colors its numbers.
    const QString dim = "\033[2m", reset = "\033[0m";
    QString line = dim + "allot" + reset + " ";
    if (p) {
        const QString color = p->state() == "over" ? "\033[31m" : p->state() == "near" ? "\033[33m" : "";
        auto part = [&](const WindowUsage &u, const char *label) {
            QString s = color + est(u.percent) + reset;
            if (u.budget >= 0)
                s += dim + "/" + pct(u.budget) + reset;
            return s + dim + " " + label + reset;
        };
        line += p->name + " " + part(p->weekly, "wk") + "  " + part(p->session, "5h");
        // Fable's allowance only shows where it's budgeted; it would crowd
        // every other project's line.
        if (p->fable.budget >= 0)
            line += "  " + part(p->fable, "fable");
    }
    if (r.weekly.current >= 0)
        line += dim + "  · plan " + pct(r.weekly.current) + " wk " + pct(r.session.current) + " 5h"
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
    const Report r = Reports::build(store, budgets, QDateTime::currentMSecsSinceEpoch());
    const ProjectUsage *p = sessionProject(r, input);
    if (!p)
        return 0;

    QStringList over, near;
    for (const auto &[u, label] : {std::pair<const WindowUsage *, QString>{&p->weekly, "weekly"},
                                   {&p->session, "5-hour session"}, {&p->fable, "Fable weekly"}}) {
        const QString line = QStringLiteral("%1 of the plan's %2 limit used, budget %3")
                                 .arg(est(u->percent), label, pct(u->budget));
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
                  << "Status line  " << (s.statusLine ? "allot" : s.otherStatusLine.isEmpty() ? "none" : "another: " + s.otherStatusLine)
                  << "\n" << Qt::flush;
        }
        return s.connected() ? 0 : 1;
    }
    QString error;
    QStringList done;
    bool ok = false;
    if (action == "setup")
        ok = ClaudeSetup::setup(QCoreApplication::applicationFilePath(), args.contains("--replace-statusline"), &error, &done);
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
    const double n = double(count);
    if (n >= 1e9)
        return QString::number(n / 1e9, 'f', 1) + "B";
    if (n >= 1e6)
        return QString::number(n / 1e6, 'f', 1) + "M";
    if (n >= 1e3)
        return QString::number(n / 1e3, 'f', 0) + "K";
    return QString::number(count);
}

bool handles(const QStringList &args) {
    static const QStringList commands{"status", "budget", "scan", "calibration", "statusline", "hook", "mcp",
                                      "daemon", "claude", "help", "--help", "-h", "--version"};
    return !args.isEmpty() && commands.contains(args.first());
}

int run(const QStringList &args) {
    const QString command = args.value(0);
    const QStringList rest = args.mid(1);
    if (command == "status")
        return status(rest);
    if (command == "budget")
        return budget(rest);
    if (command == "scan")
        return scan(rest);
    if (command == "calibration")
        return calibration(rest);
    if (command == "statusline")
        return statusLine();
    if (command == "hook")
        return hook();
    if (command == "mcp")
        return McpServer(QDir::currentPath()).run();
    if (command == "claude")
        return claude(rest);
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
