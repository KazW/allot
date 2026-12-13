#include "cli/cli.h"

#include "app/budgetrules.h"
#include "app/reportservice.h"
#include "cli/daemon.h"
#include "domain/budgets.h"
#include "domain/week.h"
#include "infra/paths.h"
#include "infra/sqlite/backupkit.h"
#include "infra/system/zone.h"
#include "mcp/mcpserver.h"
#include "runtime.h"
#include "qtstd.h"
#include "setuptext.h"
#include "budgettext.h"
#include "infra/config/budgetjson.h"
#include "qtjson.h"
#include "reportjson.h"
#include "rulingtext.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QProcess>
#include <QTextStream>
#include <QTimeZone>
#include <algorithm>
#include <optional>
#include <cmath>
#include <cstdint>
#include <utility>
#include <numeric>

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

QString when(std::int64_t ms) {
    return ms > 0 ? QDateTime::fromMSecsSinceEpoch(ms).toString("ddd HH:mm") : QStringLiteral("unknown");
}

// --account ID, or whoever this command runs as.
std::string accountArg(const AccountSource &accounts, const QStringList &args) {
    const qsizetype at = args.indexOf("--account");
    return at >= 0 && at + 1 < args.size() ? toStd(args.value(at + 1)) : accounts.commandLineAccount();
}

QString projectPath(const ProjectResolver &projects, const QString &directory) {
    return toQt(projects.canonical(toStd(QDir(directory).absolutePath())));
}

QByteArray readStdin() {
    QFile in;
    if (!in.open(stdin, QIODevice::ReadOnly))
        return {};
    return in.readAll();
}

// "  weekly 25.0%  session 25.0% (follows weekly)": a budget's share in each
// window, and which of them follow the primary window's.
QString budgetText(const ProviderInfo &provider, const Budget &budget) {
    const std::string &primary = provider.primary().id;
    QString text;
    for (const WindowSpec &w : provider.windows) {
        text += "  " + toQt(w.label) + " " + pct(budget.effective(w.id, primary));
        if (budget.follows(w.id, primary))
            text += " (follows " + toQt(provider.primary().label) + ")";
    }
    return text;
}

// The budget's shares as {id: {"percent", "source": "explicit"|"follows"|null, "follows": id}}:
// the share that applies in each window and where it comes from.
QJsonObject sharesJson(const ProviderInfo &provider, const Budget &budget) {
    const std::string &primary = provider.primary().id;
    QJsonObject o;
    for (const WindowSpec &w : provider.windows) {
        const double percent = budget.effective(w.id, primary);
        QJsonObject share{{"percent", percent < 0 ? QJsonValue() : QJsonValue(percent)}};
        const bool follows = budget.follows(w.id, primary);
        share.insert("source", percent < 0 ? QJsonValue() : QJsonValue(follows ? "follows" : "explicit"));
        if (follows)
            share.insert("follows", toQt(primary));
        o.insert(toQt(w.id), share);
    }
    return o;
}

QStringList windowIds(const ProviderInfo &provider) {
    QStringList ids;
    ids.reserve(static_cast<qsizetype>(provider.windows.size()));
    for (const WindowSpec &w : provider.windows)
        ids << toQt(w.id);
    return ids;
}

// "--weekly N, --session N", as the provider declares them.
QString windowFlags(const ProviderInfo &provider) {
    QStringList flags;
    const auto idList = windowIds(provider);
    flags.reserve(idList.size());
    for (const QString &id : idList)
        flags << "--" + id + " N";
    return flags.join(", ");
}

// --ID N for each window the provider declares, and --window ID=N for any of
// them, as the shares to change (a negative one for `clear`: back to following
// the primary window's). Changes go through the budget service, which starts
// from what is stored, so a share cleared there is cleared in what applies.
// Returns the problem, empty when the arguments are fine.
QString parseShares(const ProviderInfo &provider, const QStringList &args, bool (*valid)(double), const QString &what,
                    ShareChanges *changes) {
    QVector<QPair<QString, QString>> wanted;  // window id, the argument that names it
    wanted.reserve(static_cast<qsizetype>(provider.windows.size()));
    for (const WindowSpec &w : provider.windows) {
        const qsizetype at = args.indexOf("--" + w.id);
        if (at >= 0)
            wanted.append({toQt(w.id), args.value(at + 1)});
    }
    for (qsizetype at = args.indexOf("--window"); at >= 0; at = args.indexOf("--window", at + 1)) {
        if (at + 1 >= args.size())
            return "--window takes ID=PERCENT, with ID one of " + windowIds(provider).join(", ");
        const QString given = args.value(at + 1);
        const QString id = given.section('=', 0, 0);
        if (!provider.window(toStd(id)))
            return "--window takes ID=PERCENT, with ID one of " + windowIds(provider).join(", ");
        wanted.append({id, given.section('=', 1)});
    }
    for (const auto &[window, text] : wanted) {
        if (text == "clear") {  // back to following the primary window's share
            changes->insert_or_assign(toStd(window), -1);
            continue;
        }
        bool ok = false;
        const double value = text.toDouble(&ok);
        if (!ok || !valid(value))
            return "--" + window + " takes " + what + ", or clear";
        changes->insert_or_assign(toStd(window), value);
    }
    if (wanted.isEmpty())
        return "Give " + windowFlags(provider) + ", or a mix";
    return {};
}

// Opens the store and budgets and builds the report; nullopt-style via ok.
struct Context {
    explicit Context(const QString &providerId) : runtime(providerId) {}
    Runtime runtime;
    Budgets budgets;
};

// With one provider there is nothing to choose.
void providerHint() {
    if (Runtime::providerIds().size() > 1)
        out() << "\nstatus, accounts, budget, reserve, project, scan, calibration, statusline, hook and mcp take\n"
                 "--provider ID (one of "
              << Runtime::providerIds().join(", ") << "; default " << Runtime::defaultProviderId()
              << "), as does open; `allot providers [--json]` lists them\n";
}

// A help line: a left column of 39 characters, then what the command does.
QString helpLine(const QString &command, const QString &what = {}) {
    return what.isEmpty() ? "  allot " + command + "\n" : ("  allot " + command).leftJustified(39) + what + "\n";
}

// The backup commands' lines of the help.
QString backupHelp() {
    const QString pad(39, ' ');
    return helpLine("backup [--json]", "Copy the database to the backups folder now") + pad
           + "(the daemon does it daily, and a migration does first)\n"
           + helpLine("backups [--json]", "The copies, with their sizes")
           + helpLine("restore FILE [--json]", "Put a copy back, keeping the current database as a copy;") + pad
           + "refused while the daemon runs (systemctl --user stop allot)\n";
}

void usage() {
    Runtime runtime;
    const ProviderInfo &info = runtime.info();
    const SetupStatus setup = runtime.provider().integration().status();
    const QString pad(39, ' ');
    QString flags;
    for (const WindowSpec &w : info.windows)
        flags += " [--" + w.id + " N]";
    QStringList ids;
    ids.reserve(static_cast<qsizetype>(info.windows.size()));
    for (const WindowSpec &w : info.windows)
        ids << toQt(w.id);
    const QString p = toQt(info.id);
    const QString text =
        "allot – each project's share of your " + toQt(info.planName)
        + "\n\n"
          "Usage:\n"
        + helpLine("[open]", "Open the window") + helpLine("status [DIR] [--all] [--json] [--account ID]") + pad
        + "Usage and budget for a project (default: here)\n"
        + helpLine("status --week N|DATE [--json]", "Every project's usage in a past week: -1 is last week,") + pad
        + "DATE the week holding it (weeks follow the account's resets)\n"
        + helpLine("accounts [--json]", "The accounts and their plans")
        + helpLine("budget set DIR" + flags + " [--window ID=N]") + pad + "Allot N% of a limit window of the plan: "
        + ids.join(", ") + "\n" + pad + "A window left unset follows the " + toQt(info.primary().label)
        + " share; `--ID clear` goes back to that\n" + helpLine("budget clear DIR", "Remove a project's budget")
        + helpLine("budget list [--json]", "Every budget") + helpLine("budget default" + flags + " [--json]") + pad
        + "The budget of every project without its own (no flags: show it)\n"
        + helpLine("budget default clear", "Back to no cap for projects without a budget")
        + helpLine("reserve set" + flags + " [--json]") + pad
        + "Hold N% of a window back: once the plan reaches 100% minus it,\n" + pad
        + "only reserve users may go on (windows follow the " + toQt(info.primary().label) + " one)\n"
        + helpLine("reserve clear", "No reserve")
        + helpLine("reserve allow DIR", "DIR may use the reserve (e.g. system work)")
        + helpLine("reserve disallow DIR", "Take that back")
        + helpLine("reserve [list] [--json]", "The reserve and its users")
        + helpLine("project rename DIR NAME", "Show NAME for a project instead of its folder name")
        + helpLine("project rename DIR --clear", "Go back to the folder name")
        + helpLine("project merge FROM INTO", "Count FROM's usage, history and budget under INTO") + pad
        + "(INTO's budget wins when both have one)\n" + helpLine("project unmerge FROM", "Split FROM back out")
        + helpLine("project list [--json]", "Every name and merge") + helpLine("scan [--json]", "Read new usage now")
        + helpLine("calibration [--check] [--json] [--account ID]") + pad
        + "How the percentages are estimated; --check tests\n" + pad
        + "them against the limits the account actually hit\n" + helpLine(p + " setup [--replace-statusline]") + pad
        + "Set up: " + setuptext::allParts(setup) + "\n" + helpLine(p + " remove", "Undo " + p + " setup")
        + helpLine("bar install | remove", "Put allot's widget on the Omarchy bar, or take it off")
        + helpLine(p + " status [--json]", "Whether " + toQt(info.name) + " is connected") + backupHelp()
        + helpLine("daemon", "Background service (systemctl --user enable --now allot)")
        + "\n"
          "Run by "
        + toQt(info.name) + ", not by hand:\n"
        + (setup.part("statusLine") ? helpLine("statusline", "Status line: records the plan's readings") : QString())
        + helpLine("hook", "Budget hook: blocks prompts over budget")
        + helpLine("mcp", "MCP server with the budget tools and skill");
    out() << text;
    providerHint();
    out() << Qt::flush;
}

void printProject(const Report &r, const ProjectUsage &p) {
    out() << toQt(p.name) << "  " << toQt(p.path) << "\n";
    const qsizetype labelWidth =
        std::accumulate(r.windows.cbegin(), r.windows.cend(), qsizetype{0}, [](qsizetype width, const WindowState &w) {
            return std::max(width, toQt(w.spec.label).size());
        });
    for (const WindowState &w : r.windows) {
        if (!p.lists(w))
            continue;
        const WindowUsage u = p.usage(w.spec.id);
        out() << "  " << toQt(w.spec.label).leftJustified(labelWidth) << "  " << est(u.percent) << " of plan";
        if (u.budget >= 0) {
            out() << " · " << (u.budgetDefault ? "default " : "") << "budget " << pct(u.budget);
            if (const WindowState *followed = u.budgetFollows.empty() ? nullptr : r.window(u.budgetFollows))
                out() << " (follows " << toQt(followed->spec.label) << ")";
            out() << "  " << toQt(u.state());
        }
        if (!u.reserve.empty())
            out() << (u.budget >= 0 ? "" : "  ") << " · "
                  << (u.reserve == "reached" ? "plan reserve reached: blocked" : "near the plan's reserve");
        out() << "\n";
    }
    if (p.reserveUser
        && std::any_of(r.windows.begin(), r.windows.end(), [](const WindowState &w) { return w.reserve >= 0; }))
        out() << "  reserve user: may go on into the plan's reserve\n";
    const Tokens &t = p.usage(r.primary().spec.id).tokens;
    out() << "  this week " << tokens(t.output) << " out · " << tokens(t.input) << " in · "
          << tokens(t.cacheWrite5m + t.cacheWrite1h) << " cache write · " << tokens(t.cacheRead) << " cache read\n";
}

void printPlan(const Report &r, const ProviderInfo &provider) {
    out() << "Account   " << toQt(r.account.label)
          << (r.account.plan.empty() ? QString() : " (" + toQt(r.account.plan) + ")") << "\n";
    const std::vector<const WindowState *> shown = r.shownWindows();
    out() << "Plan     ";
    for (const WindowState *w : shown)
        out() << (w == shown.front() ? " " : "   ") << toQt(w->spec.label) << " " << pct(w->current) << " (resets "
              << when(w->resetsAt) << ")";
    out() << "\n";
    QStringList reserves;
    for (const WindowState *w : shown)
        if (w->reserve >= 0)
            reserves << toQt(w->spec.label) + " " + pct(w->reserve) + " (held back above " + pct(w->reserveLine())
                            + ", "
                            + (w->reserveState() == "none" ? QStringLiteral("no reading") : toQt(w->reserveState()))
                            + ")";
    if (!reserves.isEmpty())
        out() << "Reserve   " << reserves.join("  ") << "\n";
    for (const WindowState *w : shown) {
        out() << "          " << toQt(w->spec.label) << ": ";
        if (!w->known)
            out() << "no readings yet; run `allot " << toQt(provider.id) << " setup` and use " << toQt(provider.name)
                  << "\n";
        else if (w->fit.calibrated)
            out() << "calibrated from " << w->fit.intervals << " steps, ±" << QString::number(w->fit.rmse, 'f', 1)
                  << " pts · elsewhere " << pct(w->elsewhere) << "\n";
        else
            out() << "calibrating (" << w->fit.intervals << "/" << Calibration::MinimumIntervals
                  << " steps); split by API price ratios\n";
    }
}

// A past week: usage only, every project, with the plan's share when the
// week has readings and the share of tokens when it has none.
void printWeek(const WeekReport &w) {
    const auto day = [](std::int64_t ms) { return QDateTime::fromMSecsSinceEpoch(ms).toString("ddd MMM d HH:mm"); };
    out() << "Account   " << toQt(w.account.label)
          << (w.account.plan.empty() ? QString() : " (" + toQt(w.account.plan) + ")") << "\n";
    out() << "Week      " << day(w.start) << " to " << day(w.end) << " ("
          << (w.offset == 0 ? QString("this week")
                            : QString::number(-w.offset) + (w.offset == -1 ? " week back" : " weeks back"))
          << ")\n";
    if (w.known)
        out() << "Plan      " << toQt(w.window.label) << " " << pct(w.percent) << " at the end · "
              << (w.calibrated ? "calibrated on this week's readings" : "split by API price ratios") << " · elsewhere "
              << pct(w.elsewhere) << "\n";
    else
        out()
            << "Plan      the plan's percentage isn't known for this week (no readings of it); shares are of the week's tokens\n";
    out() << "Usage only: budgets have no history.\n";
    for (const WeekProject &p : w.projects) {
        out() << "\n" << toQt(p.name) << "  " << toQt(p.path) << "\n";
        out() << "  " << (w.known ? est(p.percent) + " of plan" : pct(p.tokenShare) + " of tokens") << "\n";
        for (const auto &[model, used] : p.byModel)
            out() << "  " << toQt(model) << "  " << tokens(used.output) << " out · " << tokens(used.input) << " in · "
                  << tokens(used.cacheWrite5m + used.cacheWrite1h) << " cache write · " << tokens(used.cacheRead)
                  << " cache read\n";
    }
    if (w.projects.empty())
        out() << "\nNo usage recorded in this week.\n";
    out() << Qt::flush;
}

// What `allot status` was asked: the folder, whether to list every project,
// and a past week if one was named.
struct StatusArgs {
    QString directory = QDir::currentPath();
    std::optional<WeekRequest> week;
    bool all = false;
    bool json = false;
    bool badWeek = false;
};

StatusArgs parseStatusArgs(const QStringList &args) {
    StatusArgs a;
    a.json = args.contains("--json");
    a.all = args.contains("--all");
    for (int i = 0; i < args.size(); ++i) {
        if (args[i] == "--week") {
            a.week = Weeks::parse(args.value(i + 1).toStdString(), SystemZone());
            if (!a.week) {
                a.badWeek = true;
                return a;
            }
            ++i;
        } else if (args[i] == "--account") {
            ++i;
        } else if (!args[i].startsWith("--")) {
            a.directory = args[i];
        }
    }
    return a;
}

int statusWeek(Context &c, const StatusArgs &a, WeekRequest week, const QStringList &args) {
    const WeekReport w = c.runtime.weeks().build(c.budgets, {accountArg(c.runtime.provider().accounts(), args), week});
    if (!w.ok())
        return fail(toQt(w.error), a.json);
    if (a.json)
        printJson(weekReportJson(w));
    else
        printWeek(w);
    return 0;
}

int statusAll(const Context &c, const StatusArgs &a, const Report &r) {
    if (a.json) {
        printJson(reportJson(r));
        return 0;
    }
    printPlan(r, c.runtime.info());
    for (const auto &p : r.projects) {
        if (!r.active(p))
            continue;
        out() << "\n";
        printProject(r, p);
    }
    out() << Qt::flush;
    return 0;
}

int statusFolder(Context &c, const StatusArgs &a, const Report &r) {
    const ProjectUsage *p = r.find(toStd(QDir(a.directory).absolutePath()));
    if (!p)
        p = r.find(toStd(projectPath(c.runtime.provider().projects(), a.directory)));
    if (a.json) {
        QJsonObject o = windowsJson(r);
        o.insert("directory", QDir(a.directory).absolutePath());
        o.insert("account", accountJson(r.account));
        o.insert("project", p ? projectJson(r, *p) : QJsonValue());
        printJson(o);
        return 0;
    }
    printPlan(r, c.runtime.info());
    out() << "\n";
    if (p)
        printProject(r, *p);
    else
        out() << "No " << toQt(c.runtime.info().name) << " usage recorded under " << QDir(a.directory).absolutePath()
              << " yet.\n";
    out() << Qt::flush;
    return 0;
}

int status(const QString &providerId, const QStringList &args) {
    const StatusArgs a = parseStatusArgs(args);
    if (a.badWeek)
        return fail("--week takes 0 for this week, -1 for last week, -2 for the one before, or a date like "
                    "2026-11-24 for the week holding it",
                    a.json);
    Context c(providerId);
    if (!c.runtime.open())
        return fail(c.runtime.error(), a.json);
    if (const Outcome loaded = c.runtime.budgets().load(c.budgets); !loaded.ok())
        return fail(toQt(loaded.error), a.json);
    c.runtime.sync().refresh();
    if (a.week && !a.week->current())
        return statusWeek(c, a, *a.week, args);
    // A folder without usage is held to the default budget and the reserve too.
    ReportRequest request{accountArg(c.runtime.provider().accounts(), args)};
    if (!a.all && (c.budgets.defaultBudget().isSet() || c.budgets.reserve().isSet()))
        request.directories = {toStd(projectPath(c.runtime.provider().projects(), a.directory))};
    const Report r = c.runtime.reports().build(c.budgets, request);
    return a.all ? statusAll(c, a, r) : statusFolder(c, a, r);
}

// `allot budget default [--ID N ...] | clear`: the budget of every project
// without one of its own. With no shares given, shows it.
int defaultBudget(Runtime &runtime, const QStringList &args, bool json) {
    QStringList given = args;
    given.removeAll("--json");
    BudgetEdit edit;
    if (given == QStringList{"clear"}) {
        edit = runtime.budgets().clearDefault();
    } else if (!given.isEmpty()) {
        ShareChanges changes;
        if (const QString problem = parseShares(runtime.info(), given, Budget::validShare,
                                                "a percentage of the plan, above 0 and at most 100", &changes);
            !problem.isEmpty())
            return fail(problem, json);
        edit = runtime.budgets().changeDefault(changes);
    }
    if (!edit.ok())
        return fail(budgetErrorText(edit.error), json);
    Budgets saved;
    if (const Outcome readBack = runtime.budgets().load(saved); !readBack.ok())
        return fail(toQt(readBack.error), json);
    const Budget b = saved.defaultBudget();
    if (json)
        printJson({{"ok", true}, {"default", b.isSet() ? sharesJson(runtime.info(), b) : QJsonValue()}});
    else if (b.isSet())
        out() << "default budget (every project without one of its own)" << budgetText(runtime.info(), b) << Qt::endl;
    else
        out() << "no default budget: a project without one is not capped" << Qt::endl;
    return 0;
}

int budgetList(const Runtime &runtime, const Budgets &budgets, bool json) {
    if (json) {
        // "projects" is what the file stores (explicit shares only); "shares"
        // is what applies in each window, and where each share comes from.
        QJsonObject shares;
        for (const auto &[project, held] : budgets.all())
            shares.insert(toQt(project), sharesJson(runtime.info(), held));
        QJsonObject o{{"projects", budgetsJson(budgets).value("projects").toObject()}, {"shares", shares}};
        if (budgets.defaultBudget().isSet())
            o.insert("default", sharesJson(runtime.info(), budgets.defaultBudget()));
        printJson(o);
        return 0;
    }
    const auto &all = budgets.all();
    if (all.empty())
        out() << "No budgets. Set one with `allot budget set DIR --weekly N`.\n";
    for (const auto &[project, held] : all)
        out() << toQt(project) << budgetText(runtime.info(), held) << "\n";
    if (budgets.defaultBudget().isSet())
        out() << "default (every project without a budget)" << budgetText(runtime.info(), budgets.defaultBudget())
              << "\n";
    out() << Qt::flush;
    return 0;
}

// The edit `allot budget set|clear DIR` asks for. A bad action or share
// string comes back in `problem`.
BudgetEdit budgetEdit(Runtime &runtime, const QString &action, const QStringList &args, const QString &project,
                      QString *problem) {
    if (action == "clear")
        return runtime.budgets().clearBudget(toStd(project));
    if (action != "set") {
        *problem = "Unknown budget action " + action + "; use set, clear, or list";
        return {};
    }
    ShareChanges changes;
    *problem = parseShares(runtime.info(), args, Budget::validShare,
                           "a percentage of the plan, above 0 and at most 100", &changes);
    if (!problem->isEmpty())
        return {};
    return runtime.budgets().changeShares(toStd(project), changes);
}

void printBudgetEdited(const Runtime &runtime, const QString &project, const Budget &b, bool json) {
    if (json) {
        QJsonObject o{{"ok", true}, {"project", project}};
        // Each window's key holds the share that applies there, set or followed.
        const std::string &primary = runtime.info().primary().id;
        for (const WindowSpec &w : runtime.info().windows) {
            const double share = b.effective(w.id, primary);
            o.insert(toQt(w.id), share < 0 ? QJsonValue() : QJsonValue(share));
        }
        o.insert("shares", sharesJson(runtime.info(), b));
        printJson(o);
    } else if (b.isSet()) {
        out() << project << budgetText(runtime.info(), b) << Qt::endl;
    } else {
        out() << project << "  no budget" << Qt::endl;
    }
}

int budget(const QString &providerId, const QStringList &args) {
    const bool json = args.contains("--json");
    const QString action = args.value(0);
    Runtime runtime(providerId);
    Budgets budgets;
    if (const Outcome loaded = runtime.budgets().load(budgets); !loaded.ok())
        return fail(toQt(loaded.error), json);

    if (action == "default")
        return defaultBudget(runtime, args.mid(1), json);
    if (action == "list")
        return budgetList(runtime, budgets, json);

    if (args.size() < 2 || args.value(1).startsWith("--"))
        return fail("Name the project directory: allot budget " + action + " DIR", json);
    const QString project = projectPath(runtime.provider().projects(), args.value(1));

    QString problem;
    const BudgetEdit edit = budgetEdit(runtime, action, args, project, &problem);
    if (!problem.isEmpty())
        return fail(problem, json);
    if (!edit.ok())
        return fail(budgetErrorText(edit.error), json);
    // The edit is stored by now; a failure to read it back is a separate error.
    Budgets saved;
    if (const Outcome readBack = runtime.budgets().load(saved); !readBack.ok())
        return fail("The budget was saved, but reading it back failed: " + toQt(readBack.error), json);
    printBudgetEdited(runtime, project, saved.get(toStd(project)), json);
    return 0;
}

// `allot reserve [list] | set [--ID N ...] | clear | allow DIR | disallow DIR`:
// the part of the plan held back for the projects marked as reserve users.
// The edit `allot reserve` asks for, with the project an allow or disallow
// names. A bad action or argument comes back in `problem`.
BudgetEdit reserveEdit(Runtime &runtime, const QString &action, const QStringList &args, QString *project,
                       QString *problem) {
    if (action == "set") {
        QStringList given = args.mid(1);
        given.removeAll("--json");
        ShareChanges changes;
        *problem = parseShares(runtime.info(), given, Budget::validReserve,
                               "a percentage of the plan, above 0 and below 100", &changes);
        if (!problem->isEmpty())
            return {};
        return runtime.budgets().changeReserve(changes);
    }
    if (action == "clear")
        return runtime.budgets().clearReserve();
    if (action == "allow" || action == "disallow") {
        if (args.size() < 2 || args.value(1).startsWith("--")) {
            *problem = "Name the project directory: allot reserve " + action + " DIR";
            return {};
        }
        *project = projectPath(runtime.provider().projects(), args.value(1));
        return runtime.budgets().setReserveUser(toStd(*project), action == "allow");
    }
    if (action != "list")
        *problem = "Unknown reserve action " + action + "; use list, set, clear, allow, or disallow";
    return {};
}

void printReserve(const Runtime &runtime, const Budgets &saved, const QString &project, bool json) {
    const Budget &held = saved.reserve();
    QStringList users;
    users.reserve(static_cast<qsizetype>(saved.reserveUsers().size()));
    for (const std::string &user : saved.reserveUsers())  // sorted by the store
        users << toQt(user);
    users.sort();
    if (json) {
        QJsonObject o{{"ok", true},
                      {"reserve", held.isSet() ? sharesJson(runtime.info(), held) : QJsonValue()},
                      {"reserveUsers", QJsonArray::fromStringList(users)}};
        if (!project.isEmpty()) {
            o.insert("project", project);
            o.insert("reserveUser", saved.isReserveUser(toStd(project)));
        }
        printJson(o);
        return;
    }
    if (!project.isEmpty()) {
        out() << project
              << (saved.isReserveUser(toStd(project)) ? "  may use the plan's reserve" : "  is not a reserve user")
              << Qt::endl;
        return;
    }
    if (held.isSet())
        out() << "reserve (held back for reserve users)" << budgetText(runtime.info(), held) << "\n";
    else
        out() << "no reserve: every project may use the whole plan (set one with `allot reserve set --"
              << toQt(runtime.info().primary().id) << " N`)\n";
    for (const QString &user : std::as_const(users))
        out() << "reserve user  " << user << "\n";
    out() << Qt::flush;
}

int reserve(const QString &providerId, const QStringList &args) {
    const bool json = args.contains("--json");
    const QString action = args.isEmpty() || args.first().startsWith("--") ? QStringLiteral("list") : args.first();
    Runtime runtime(providerId);
    QString project;
    QString problem;
    const BudgetEdit edit = reserveEdit(runtime, action, args, &project, &problem);
    if (!problem.isEmpty())
        return fail(problem, json);
    if (!edit.ok())
        return fail(budgetErrorText(edit.error), json);
    Budgets saved;
    if (const Outcome readBack = runtime.budgets().load(saved); !readBack.ok())
        return fail(toQt(readBack.error), json);
    printReserve(runtime, saved, project, json);
    return 0;
}

int projectList(const Budgets &budgets, bool json) {
    if (json) {
        const QJsonObject all = budgetsJson(budgets);
        printJson({{"names", all.value("names").toObject()}, {"merges", all.value("merges").toObject()}});
        return 0;
    }
    const auto &names = budgets.names();
    const auto &merges = budgets.merges();
    if (names.empty() && merges.empty())
        out() << "No names or merges. Try `allot project rename DIR NAME` or `allot project merge FROM INTO`.\n";
    for (const auto &[path, name] : names)
        out() << toQt(path) << "  named " << toQt(name) << "\n";
    for (const auto &[path, into] : merges)
        out() << toQt(path) << "  merged into " << toQt(into) << "\n";
    out() << Qt::flush;
    return 0;
}

int projectRename(Runtime &runtime, const QStringList &operands, bool clear, bool json) {
    if (operands.isEmpty())
        return fail("Name the project directory: allot project rename DIR NAME", json);
    const QString dir = projectPath(runtime.provider().projects(), operands.value(0));
    if (clear == (operands.size() > 1) || operands.size() > 2)
        return fail(clear ? "--clear takes no name: allot project rename DIR --clear"
                          : "Give the new name: allot project rename DIR NAME (or --clear)",
                    json);
    const QString name = clear ? QString() : operands.value(1).trimmed();
    if (!clear && name.isEmpty())
        return fail("The name can't be empty; use --clear to go back to the folder name", json);
    if (const BudgetEdit edit = runtime.budgets().rename(toStd(dir), toStd(name)); !edit.ok())
        return fail(budgetErrorText(edit.error), json);
    const QString shown = name.isEmpty() ? toQt(runtime.names().displayName(toStd(dir))) : name;
    if (json)
        printJson({{"ok", true},
                   {"project", dir},
                   {"name", name.isEmpty() ? QJsonValue() : QJsonValue(name)},
                   {"displayName", shown}});
    else
        out() << dir << "  " << (name.isEmpty() ? "now named by its folder: " : "named ") << shown << Qt::endl;
    return 0;
}

int projectMerge(Runtime &runtime, const QStringList &operands, bool json) {
    if (operands.size() != 2)
        return fail("Name both projects: allot project merge FROM INTO", json);
    const QString from = projectPath(runtime.provider().projects(), operands.value(0));
    const QString into = projectPath(runtime.provider().projects(), operands.value(1));
    const MergeEdit merged = runtime.budgets().merge(toStd(from), toStd(into));
    if (!merged.edit.ok())
        return fail(budgetErrorText(merged.edit.error), json);
    const QString root = toQt(merged.root);
    // Whose entry governs now: the target's own, or the one that joined it first.
    const QString governs = toQt(merged.governing);
    const QString note =
        merged.bothBudgeted
            ? QStringLiteral(
                  "Both projects had budgets: %1's budget applies, and %2's is kept and returns if you unmerge.")
                  .arg(governs, from)
            : QString();
    if (json)
        printJson({{"ok", true},
                   {"from", from},
                   {"into", into},
                   {"project", root},
                   {"bothHadBudgets", merged.bothBudgeted},
                   {"budgetFrom", governs.isEmpty() ? QJsonValue() : QJsonValue(governs)},
                   {"note", note.isEmpty() ? QJsonValue() : QJsonValue(note)}});
    else
        out() << from << "  merged into " << into << (root != into ? " (counted under " + root + ")" : QString())
              << (note.isEmpty() ? QString() : "\n" + note) << Qt::endl;
    return 0;
}

int projectUnmerge(Runtime &runtime, const Budgets &budgets, const QStringList &operands, bool json) {
    if (operands.size() != 1)
        return fail("Name the merged project: allot project unmerge FROM", json);
    const QString from = projectPath(runtime.provider().projects(), operands.value(0));
    if (budgets.merges().count(toStd(from)) == 0)
        return fail(from + " isn't merged into another project", json);
    const QString into = toQt(budgets.merges().at(toStd(from)));
    if (const BudgetEdit edit = runtime.budgets().unmerge(toStd(from)); !edit.ok())
        return fail(budgetErrorText(edit.error), json);
    if (json)
        printJson({{"ok", true}, {"from", from}, {"was", into}});
    else
        out() << from << "  split from " << into << Qt::endl;
    return 0;
}

int project(const QString &providerId, const QStringList &args) {
    const bool json = args.contains("--json");
    const QString action = args.value(0);
    Runtime runtime(providerId);
    Budgets budgets;
    if (const Outcome loaded = runtime.budgets().load(budgets); !loaded.ok())
        return fail(toQt(loaded.error), json);

    if (action == "list")
        return projectList(budgets, json);

    QStringList operands;
    const auto argList = args.mid(1);
    for (const QString &arg : argList)
        if (arg != "--json" && arg != "--clear")
            operands << arg;

    if (action == "rename")
        return projectRename(runtime, operands, args.contains("--clear"), json);
    if (action == "merge")
        return projectMerge(runtime, operands, json);
    if (action == "unmerge")
        return projectUnmerge(runtime, budgets, operands, json);
    return fail("Unknown project action " + action + "; use rename, merge, unmerge, or list", json);
}

int scan(const QString &providerId, const QStringList &args) {
    const bool json = args.contains("--json");
    Runtime runtime(providerId);
    if (!runtime.open())
        return fail(runtime.error(), json);
    const ScanResult r = runtime.sync().scan([&](std::int64_t done, std::int64_t total) {
        if (!json && total > 0)
            err() << "\rScanning transcripts "
                  << static_cast<int>(100.0 * static_cast<double>(done) / static_cast<double>(total)) << "%"
                  << Qt::flush;
    });
    if (!json)
        err() << "\r" << Qt::flush;
    if (r.failed)
        return fail("Couldn't store what was read; it will be read again next time", json);
    if (json)
        printJson(
            {{"ok", true}, {"files", r.files}, {"bytes", static_cast<long long>(r.bytes)}, {"messages", r.messages}});
    else
        out() << "Read " << r.files << " transcripts, " << r.messages << " responses" << Qt::endl;
    return 0;
}

// Leave-one-out against every long rise of the official percentage: each
// window from its start to a "you've hit your limit" message, and the
// current window from its start to now.
int calibrationCheck(const ProviderInfo &provider, const ReportService &reports, const std::string &account,
                     bool json) {
    QJsonArray windows;
    for (const WindowSpec &window : provider.windows) {
        const CalibrationData data = reports.calibrationData(account, window);
        const auto checks =
            Calibration::crossValidate(window, provider.prices, data.readings, data.samples, {1.0, 1.0});
        QJsonArray rows;
        if (!json && !checks.empty())
            out() << toQt(window.label) << "\n";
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
        windows.append(QJsonObject{{"window", toQt(window.id)}, {"checks", rows}});
    }
    if (json)
        printJson({{"account", toQt(account)}, {"windows", windows}});
    else
        out() << Qt::flush;
    return 0;
}

int accounts(const QString &providerId, const QStringList &args) {
    Runtime runtime(providerId);
    const Accounts a = runtime.provider().accounts().accounts();
    if (args.contains("--json")) {
        QJsonArray list;
        for (const auto &account : a.all()) {
            QJsonObject o = accountJson(account);
            o.insert("active", account.id == a.active());
            list.append(o);
        }
        printJson({{"accounts", list}, {"active", toQt(a.active())}});
        return 0;
    }
    for (const auto &account : a.all())
        out() << (account.id == a.active() ? "* " : "  ") << toQt(account.id).leftJustified(8)
              << toQt(account.label).leftJustified(10) << toQt(account.plan) << "\n";
    out() << Qt::flush;
    return 0;
}

// The providers on offer, for the bar and scripts: the default first.
int providers(const QStringList &args) {
    QJsonArray list;
    const QStringList ids = Runtime::providerIds();
    for (const QString &id : ids) {
        const Runtime runtime(id);
        const ProviderInfo &info = runtime.info();
        list.append(QJsonObject{{"id", toQt(info.id)},
                                {"name", toQt(info.name)},
                                {"planName", toQt(info.planName)},
                                {"primary", toQt(info.primary().id)}});
    }
    if (args.contains("--json")) {
        printJson({{"providers", list}});
        return 0;
    }
    for (const auto &value : std::as_const(list))
        out() << value.toObject().value("id").toString().leftJustified(8) << value.toObject().value("name").toString()
              << "\n";
    out() << Qt::flush;
    return 0;
}

int calibration(const QString &providerId, const QStringList &args) {
    Context c(providerId);
    if (!c.runtime.open())
        return fail(c.runtime.error(), args.contains("--json"));
    // Unreadable budgets fail open: calibration doesn't use them.
    if (!c.runtime.budgets().load(c.budgets).ok())
        c.budgets = Budgets();
    c.runtime.sync().importReadings();
    const std::string account = accountArg(c.runtime.provider().accounts(), args);
    if (args.contains("--check"))
        return calibrationCheck(c.runtime.info(), c.runtime.reports(), account, args.contains("--json"));
    const Report r = c.runtime.reports().build(c.budgets, {account, true});
    if (args.contains("--json")) {
        QJsonObject fits;
        for (const WindowState &w : r.windows)
            fits.insert(toQt(w.spec.id), fitJson(w.fit));
        printJson(fits);
        return 0;
    }
    for (const WindowState &window : r.windows) {
        const WindowState *w = &window;
        out() << toQt(w->spec.label) << ": " << (w->fit.calibrated ? "calibrated" : "calibrating") << ", "
              << w->fit.intervals << " steps, " << w->fit.outliers << " from elsewhere, ±"
              << QString::number(w->fit.rmse, 'f', 2) << " pts\n";
        for (const auto &[family, rate] : w->fit.perUnit) {
            if (w->fit.calibrated)
                out() << "  " << toQt(family) << ": 1M output tokens ≈ " << pct(rate * 5e6) << " of the plan\n";
            else
                out() << "  " << toQt(family) << ": price ratio " << rate << "\n";
        }
    }
    out() << Qt::flush;
    return 0;
}

// ANSI: the dim parts recede, and the project's state colors its numbers.
QString dim() { return QStringLiteral("\033[2m"); }
QString reset() { return QStringLiteral("\033[0m"); }

QString statusLineProject(const Report &r, const ProjectUsage &p) {
    const QString color = p.state() == "over" ? "\033[31m" : p.state() == "near" ? "\033[33m" : "";
    const auto part = [&](const WindowUsage &u, const QString &label) {
        QString s = color + est(u.percent) + reset();
        if (u.budget >= 0)
            s += dim() + "/" + pct(u.budget) + reset();
        return s + dim() + " " + label + reset();
    };
    QString line = toQt(p.name);
    // A window that only counts some models shows only where it's
    // budgeted; it would crowd every other project's line.
    for (const WindowState &w : r.windows)
        if (p.listsCompactly(w))
            line += (w.spec.primary ? " " : "  ") + part(p.usage(w.spec.id), toQt(w.spec.shortLabel));
    return line;
}

QString statusLinePlan(const Report &r) {
    QString line = dim() + "  · plan";
    const auto shown = r.shownWindows();
    for (const WindowState *w : shown)
        line += " " + pct(w->current) + " " + toQt(w->spec.shortLabel);
    return line + reset();
}

// The reserve: held back (dim), near, or reached; the project's own
// standing says whether it is blocked by it or may use it.
QString statusLineReserve(const Report &r, const ProjectUsage *p) {
    QString line;
    for (const WindowState *w : r.shownWindows()) {
        const QString state = toQt(w->reserveState());
        if (state == "none")
            continue;
        const bool user = p != nullptr && p->reserveUser;
        if (state == "reached" || state == "near") {
            const QString color = user ? "" : state == "reached" ? "\033[31m" : "\033[33m";
            line += "  " + color + (state == "reached" ? (user ? "reserve in use" : "reserve reached") : "near reserve")
                    + reset() + dim() + " " + toQt(w->spec.shortLabel) + reset();
        } else if (w->spec.primary) {
            line += dim() + "  · reserve " + pct(w->reserve) + reset();
        }
    }
    return line;
}

int statusLine(const QString &providerId) {
    Runtime runtime(providerId);
    const SessionEvent event = runtime.provider().integration().sessionEvent(readStdin().toStdString());
    if (!runtime.open()) {
        out() << "allot: " << runtime.error() << Qt::endl;
        return 0;
    }
    const SessionView session = runtime.sessions().statusLine(event);
    const Report &r = session.report;
    const ProjectUsage *p = session.project ? &*session.project : nullptr;

    QString line = dim() + "allot" + reset() + " ";
    if (p)
        line += statusLineProject(r, *p);
    if (r.primary().current >= 0)
        line += statusLinePlan(r);
    line += statusLineReserve(r, p);
    out() << line << Qt::endl;
    return 0;
}

int hook(const QString &providerId) {
    // Never stop someone's work because allot itself broke: any failure here
    // lets the prompt through.
    Runtime runtime(providerId);
    Integration &integration = runtime.provider().integration();
    const std::string payload = readStdin().toStdString();
    const SessionEvent event = integration.sessionEvent(payload);
    // However it goes, the agent hears from hookReply exactly once, so it can
    // count this call toward the turn it belongs to: a call skipped because
    // allot failed would leave a later one looking like the turn's first. A
    // failure, or a folder allot knows no project in, has an empty verdict.
    HookVerdict verdict;
    if (runtime.open()) {
        const std::optional<SessionView> session = runtime.sessions().promptSubmitted(event);
        if (session && session->project) {
            const ProjectUsage *p = &*session->project;
            const std::vector<Ruling> rulings = BudgetRules::judge(runtime.info(), session->report, *p);
            verdict.blocked = toStd(rulingSentence(*p, rulings, true));
            verdict.nearing = toStd(rulingSentence(*p, rulings, false));
        }
    }
    const std::string reply = integration.hookReply(payload, verdict);
    if (!reply.empty())
        out() << toQt(reply) << Qt::endl;
    return 0;
}

// The bar widget ships in the package (/usr/share/allot/omarchy-plugin);
// the shell only loads plugins from ~/.config/omarchy/plugins, so install
// links it there (pacman keeps owning and updating the files) and asks
// Omarchy to put it on the bar beside its Agents icon.
bool runBarCommand(const QString &program, const QStringList &arguments, QString *output) {
    QProcess p;
    p.start(program, arguments);
    const bool ok = p.waitForFinished(20000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    *output = QString::fromUtf8(p.readAllStandardOutput() + p.readAllStandardError()).trimmed();
    return ok;
}

int barInstall(const QString &source, const QString &link, bool json) {
    QString output;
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
        runBarCommand("omarchy-restart-shell", {}, &output);
    else
        runBarCommand("omarchy-shell", {"shell", "rescanPlugins"}, &output);
    if (!runBarCommand("omarchy-plugin-enable", {"allot.bar", "--after", "omarchy.agents"}, &output)
        && !runBarCommand("omarchy-plugin-enable", {"allot.bar", "--section", "right"}, &output))
        return fail("Omarchy didn't add the widget to the bar: " + output, json);
    return 0;
}

int barRemove(const QString &link, bool json) {
    QString output;
    runBarCommand("omarchy-plugin-disable", {"allot.bar"}, &output);
    if (QFileInfo(link).isSymLink() && !QFile::remove(link))
        return fail("Can't remove " + link, json);
    runBarCommand("omarchy-shell", {"shell", "rescanPlugins"}, &output);
    return 0;
}

int barCommand(const QStringList &args) {
    const bool json = args.contains("--json");
    const QString action = args.value(0);
    const QString source = qEnvironmentVariableIsEmpty("ALLOT_PLUGIN_SOURCE")
                               ? QStringLiteral("/usr/share/allot/omarchy-plugin")
                               : qEnvironmentVariable("ALLOT_PLUGIN_SOURCE");
    const QString configHome = qEnvironmentVariableIsEmpty("XDG_CONFIG_HOME") ? QDir::homePath() + "/.config"
                                                                              : qEnvironmentVariable("XDG_CONFIG_HOME");
    const QString link = configHome + "/omarchy/plugins/allot.bar";
    int code = 0;
    if (action == "install")
        code = barInstall(source, link, json);
    else if (action == "remove")
        code = barRemove(link, json);
    else
        return fail("Use allot bar install or allot bar remove", json);
    if (code != 0)
        return code;
    if (json)
        printJson({{"ok", true}, {"link", link}});
    else
        out() << (action == "install" ? "allot is on the bar, next to Agents." : "Removed allot from the bar.")
              << Qt::endl;
    return 0;
}

const char *kindName(BackupKind kind) {
    switch (kind) {
    case BackupKind::PreMigration:
        return "pre-migration";
    case BackupKind::PreRestore:
        return "pre-restore";
    case BackupKind::Daily:
    default:
        return "daily";
    }
}

QString sizeText(std::int64_t bytes) {
    return QLocale::c().formattedDataSize(static_cast<qint64>(bytes), 1, QLocale::DataSizeSIFormat);
}

QJsonObject backupJson(const BackupEntry &entry) {
    const QDateTime taken = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(entry.at), QTimeZone::systemTimeZone());
    QJsonObject o{{"name", toQt(entry.name)},       {"path", toQt(entry.path)},
                  {"kind", kindName(entry.kind)},   {"size", static_cast<qint64>(entry.size)},
                  {"compressed", entry.compressed}, {"takenAt", taken.toString(Qt::ISODate)}};
    if (entry.kind == BackupKind::PreMigration)
        o.insert("version", entry.version);
    return o;
}

// `allot backup`: a copy now, whose path is what is printed. It counts as one
// of the daily copies.
int backup(const QStringList &args) {
    const bool json = args.contains("--json");
    BackupKit kit;
    const BackupMade made = kit.service().backUp(BackupKind::Daily);
    if (!made.outcome.ok())
        return fail(toQt(made.outcome.error), json);
    if (!made.pruneOutcome.ok())
        err() << "allot: backed up, but couldn't delete old copies: " << toQt(made.pruneOutcome.error) << Qt::endl;
    if (json) {
        QJsonObject o = backupJson(made.entry);
        o.insert("ok", true);
        printJson(o);
    } else {
        out() << toQt(made.entry.path) << Qt::endl;
    }
    return 0;
}

// `allot backups`: the copies there are, newest first.
int backups(const QStringList &args) {
    BackupKit kit;
    const std::vector<BackupEntry> entries = kit.service().list();
    if (args.contains("--json")) {
        QJsonArray list;
        for (const BackupEntry &entry : entries)
            list.append(backupJson(entry));
        printJson({{"backups", list}});
        return 0;
    }
    if (entries.empty())
        out() << "No backups yet; `allot backup` makes one" << Qt::endl;
    for (const BackupEntry &entry : entries) {
        out() << toQt(entry.name).leftJustified(40) << sizeText(entry.size).rightJustified(10) << "  "
              << kindName(entry.kind);
        if (entry.kind == BackupKind::PreMigration)
            out() << " (schema " << entry.version << ")";
        out() << "\n";
    }
    out() << Qt::flush;
    return 0;
}

// `allot restore FILE`: a path, or the name of a copy in the backups folder.
int restore(const QStringList &args) {
    const bool json = args.contains("--json");
    QStringList operands = args;
    operands.removeAll("--json");
    if (operands.size() != 1)
        return fail("Usage: allot restore FILE [--json]", json);
    BackupKit kit;
    if (const BackupResult restored = kit.service().restore(toStd(operands.first())); !restored.ok())
        return fail(backupProblemText(restored), json);
    if (json)
        printJson({{"ok", true}, {"restored", operands.first()}});
    else
        out() << "Restored " << operands.first() << "; the database it replaced is kept in " << kit.store().folder()
              << Qt::endl;
    return 0;
}

// `allot <provider> setup | remove | status`: connects allot to the provider's agent.
int providerCommand(const QString &providerId, const QStringList &args) {
    const bool json = args.contains("--json");
    const QString action = args.value(0, "status");
    Runtime runtime;
    Provider *provider = runtime.provider(providerId);
    if (!provider)
        return fail("Unknown provider " + providerId, json);
    Integration &integration = provider->integration();
    if (action == "status") {
        const SetupStatus s = integration.status();
        if (json) {
            printJson(setupStatusJson(s));
        } else {
            for (const SetupPart &part : s.parts)
                out() << toQt(part.label).leftJustified(12) << " " << toQt(part.state) << "\n";
            out() << Qt::flush;
        }
        return s.connected() ? 0 : 1;
    }
    SetupResult result;
    if (action == "setup")
        result = integration.connect(
            {toStd(QCoreApplication::applicationFilePath()), args.contains("--replace-statusline")});
    else if (action == "remove")
        result = integration.disconnect();
    else
        return fail("Unknown " + providerId + " action " + action + "; use setup, remove, or status", json);
    if (!result.ok())
        return fail(toQt(result.error), json);
    QStringList done;
    done.reserve(static_cast<qsizetype>(result.done.size()));
    for (const std::string &line : result.done)
        done << toQt(line);
    if (json)
        printJson({{"ok", true}, {"done", QJsonArray::fromStringList(done)}});
    else
        out() << (done.isEmpty() ? QStringLiteral("Already done.") : done.join("\n")) << Qt::endl;
    return 0;
}
}

QString tokens(std::int64_t count) {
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
    static const QStringList commands{"status", "accounts",    "budget",     "reserve", "project",
                                      "scan",   "calibration", "statusline", "hook",    "mcp",
                                      "bar",    "daemon",      "providers",  "help",    "--help",
                                      "-h",     "--version",   "backup",     "backups", "restore"};
    return !args.isEmpty() && (commands.contains(args.first()) || Runtime::providerIds().contains(args.first()));
}

namespace {
// Takes `--provider ID` out of a command's arguments and returns the id, the
// default one when it isn't given. A missing or unknown id sets problem to a
// message that says which ids there are.
QString takeProvider(QStringList &args, QString &problem) {
    const qsizetype at = args.indexOf("--provider");
    if (at < 0)
        return Runtime::defaultProviderId();
    // A following option isn't the id: leave it for the command (--json says how to report the error).
    const bool given = at + 1 < args.size() && !args[at + 1].startsWith("--");
    const QString id = given ? args[at + 1] : QString();
    args.remove(at, given ? 2 : 1);
    if (!Runtime::knows(id))
        problem = "--provider takes " + Runtime::providerIds().join(", ") + (id.isEmpty() ? "" : "; not " + id);
    return id;
}

// The commands that act on one provider; nothing if `command` is not one.
std::optional<int> runPerProvider(const QString &command, const QString &providerId, const QStringList &rest) {
    if (command == "status")
        return status(providerId, rest);
    if (command == "budget")
        return budget(providerId, rest);
    if (command == "reserve")
        return reserve(providerId, rest);
    if (command == "project")
        return project(providerId, rest);
    if (command == "scan")
        return scan(providerId, rest);
    if (command == "calibration")
        return calibration(providerId, rest);
    if (command == "accounts")
        return accounts(providerId, rest);
    if (command == "statusline")
        return statusLine(providerId);
    if (command == "hook")
        return hook(providerId);
    if (command == "mcp")
        return McpServer(QDir::currentPath(), providerId).run();
    return std::nullopt;
}
}

int run(const QStringList &args) {
    const QString command = args.value(0);
    QStringList rest = args.mid(1);
    // The commands that act on one provider say which with --provider.
    static const QStringList perProvider{"status",   "budget",      "reserve",    "project", "scan",
                                         "accounts", "calibration", "statusline", "hook",    "mcp"};
    QString providerId = Runtime::defaultProviderId();
    if (perProvider.contains(command)) {
        QString problem;
        providerId = takeProvider(rest, problem);
        if (!problem.isEmpty())
            return fail(problem, rest.contains("--json"));
    }
    if (const std::optional<int> code = runPerProvider(command, providerId, rest))
        return *code;
    if (Runtime::providerIds().contains(command))
        return providerCommand(command, rest);
    if (command == "providers")
        return providers(rest);
    if (command == "bar")
        return barCommand(rest);
    if (command == "backup")
        return backup(rest);
    if (command == "backups")
        return backups(rest);
    if (command == "restore")
        return restore(rest);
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
