#include "cli/fleet.h"

#include "app/fleetviewservice.h"
#include "infra/http/hubclient.h"
#include "qtstd.h"
#include "runtime.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>
#include <optional>

namespace {
QTextStream &out() {
    static QTextStream s(stdout);
    return s;
}

int fail(const QString &message, bool json) {
    if (json)
        out() << QJsonDocument(QJsonObject{{"ok", false}, {"error", message}}).toJson(QJsonDocument::Compact)
              << Qt::endl;
    QTextStream(stderr) << "allot: " << message << Qt::endl;
    return 1;
}

void printJson(const QJsonObject &o) { out() << QJsonDocument(o).toJson(QJsonDocument::Indented) << Qt::flush; }

QString iso(std::int64_t ms) { return QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODate); }

QString option(const QStringList &args, const QString &name) {
    const qsizetype at = args.indexOf(name);
    return at >= 0 && at + 1 < args.size() ? args[at + 1] : QString();
}

// The fleet of the hub this machine is connected to; null, with the reason
// printed, when there is none.
FleetViewService *fleetOf(Runtime &runtime, bool json) {
    QString problem;
    FleetViewService *fleet = runtime.fleet(&problem);
    if (!fleet)
        fail(problem.isEmpty() ? "No hub: connect one with allot hub connect URL" : problem, json);
    return fleet;
}

FleetReadPolicy policyOf(const QStringList &args) {
    return args.contains("--fresh") ? FleetReadPolicy::ForceLive : FleetReadPolicy::PreferFresh;
}

// Fleet mode, and whether (and why) what is shown is an older answer.
void addFreshness(QJsonObject &o, bool stale, std::int64_t fetchedAt, const std::string &reason) {
    o.insert("fleet", true);
    o.insert("stale", stale);
    o.insert("fetchedAt", iso(fetchedAt));
    if (stale)
        o.insert("staleReason", toQt(reason));
}

void printBanner(const QString &what, bool stale, std::int64_t fetchedAt, const std::string &reason) {
    out() << "Fleet: " << what << "\n";
    if (stale)
        out() << "Stale: the hub can't be reached (" << toQt(reason) << "); as it was at " << iso(fetchedAt) << "\n";
}

// The recent use, and the limit, of an account whose plan reports no percentages.
void printTokenPool(const QJsonObject &pool) {
    const QJsonArray windows = pool.value("windows").toArray();
    for (const auto &each : windows) {
        const QJsonObject w = each.toObject();
        out() << "  " << w.value("label").toString().leftJustified(14) << w.value("tokens").toInteger() << " tokens";
        if (w.value("estimated").toBool())
            out() << ", about " << QString::number(w.value("percent").toDouble(), 'f', 1) << "% used (estimated)";
        out() << "\n";
    }
    if (!pool.value("limited").toBool())
        return;
    out() << "  limited since " << iso(pool.value("limitedAt").toInteger()) << " until "
          << iso(pool.value("retryAt").toInteger()) << "\n";
}

void printStatus(const QJsonObject &status, bool all) {
    const QJsonArray windows = status.value("windows").toArray();
    QString primary;
    for (const auto &w : windows) {
        const QString id = w.toObject().value("id").toString();
        if (w.toObject().value("primary").toBool())
            primary = id;
        const QJsonValue percent = status.value(id).toObject().value("percent");
        out() << "  " << w.toObject().value("label").toString().leftJustified(14)
              << (percent.isDouble() ? QString::number(percent.toDouble(), 'f', 1) + "%" : QStringLiteral("–")) << "\n";
    }
    if (status.contains("pool"))
        printTokenPool(status.value("pool").toObject());
    if (windows.isEmpty()) {
        const QJsonArray projects = status.value("projects").toArray();
        for (const auto &p : projects)
            out() << "  " << p.toObject().value("path").toString().leftJustified(30)
                  << p.toObject().value("allTime").toObject().value("total").toInteger() << " tokens\n";
    } else if (all) {
        out() << "\n";
        const QJsonArray projects = status.value("projects").toArray();
        for (const auto &p : projects) {
            const QJsonValue percent = p.toObject().value(primary).toObject().value("percent");
            out() << "  " << p.toObject().value("path").toString().leftJustified(30)
                  << (percent.isDouble() ? QString::number(percent.toDouble(), 'f', 1) + "%" : QStringLiteral("–"))
                  << "\n";
        }
    }
    out() << Qt::flush;
}

// The account named by --account, else the one a local status shows when the fleet has it,
// else the fleet's first; empty, with the reason printed, when there is none.
QString chooseAccount(Runtime &runtime, FleetViewService &fleet, const QStringList &args, bool json) {
    QString named = option(args, "--account");
    if (!named.isEmpty())
        return named;
    if (runtime.tokenOnly()) {
        fail("Token-only fleet status needs --account ID", json);
        return {};
    }
    const std::string provider = runtime.info().id;
    const FleetViewService::Accounts accounts = fleet.accounts(provider, policyOf(args));
    const AccountSource &source = runtime.provider().accounts();
    const std::string pinned = source.commandLineAccount();
    const std::string chosen =
        FleetViewService::pick(accounts.accounts, pinned.empty() ? source.accounts().active() : pinned);
    if (chosen.empty())
        fail(accounts.ok ? QStringLiteral("The hub has no account of %1 yet").arg(toQt(provider))
                         : toQt(accounts.error),
             json);
    return toQt(chosen);
}
}  // namespace

namespace Cli {
int fleetStatus(const QString &providerId, const QStringList &args) {
    const bool json = args.contains("--json");
    Runtime runtime(providerId);
    FleetViewService *fleet = fleetOf(runtime, json);
    if (!fleet)
        return 1;
    const QString account = chooseAccount(runtime, *fleet, args, json);
    if (account.isEmpty())
        return 1;
    const FleetViewService::View view = fleet->status(toStd(providerId), toStd(account), policyOf(args));
    if (!view.ok)
        return fail(toQt(view.error), json);
    QJsonObject status = QJsonDocument::fromJson(QByteArray::fromStdString(view.payload)).object();
    if (json) {
        addFreshness(status, view.stale, view.fetchedAt, view.error);
        printJson(status);
        return 0;
    }
    printBanner(
        QStringLiteral("%1, account %2").arg(runtime.tokenOnly() ? providerId : toQt(runtime.info().name), account),
        view.stale, view.fetchedAt, view.error);
    printStatus(status, args.contains("--all"));
    return 0;
}

int fleetAccounts(const QString &providerId, const QStringList &args) {
    const bool json = args.contains("--json");
    Runtime runtime(providerId);
    FleetViewService *fleet = fleetOf(runtime, json);
    if (!fleet)
        return 1;
    const FleetViewService::Accounts accounts = fleet->accounts(runtime.info().id, policyOf(args));
    if (!accounts.ok)
        return fail(toQt(accounts.error), json);
    const QString active =
        toQt(FleetViewService::pick(accounts.accounts, runtime.provider().accounts().accounts().active()));
    if (json) {
        QJsonArray list;
        for (const std::string &id : accounts.accounts)
            list.append(QJsonObject{{"id", toQt(id)},
                                    {"label", toQt(id)},
                                    {"name", toQt(id)},
                                    {"plan", QString()},
                                    {"primary", false},
                                    {"active", toQt(id) == active}});
        QJsonObject o{{"accounts", list}, {"active", active}};
        addFreshness(o, accounts.stale, accounts.fetchedAt, accounts.error);
        printJson(o);
        return 0;
    }
    printBanner(toQt(runtime.info().name), accounts.stale, accounts.fetchedAt, accounts.error);
    for (const std::string &id : accounts.accounts)
        out() << (toQt(id) == active ? "* " : "  ") << toQt(id) << "\n";
    out() << Qt::flush;
    return 0;
}
}  // namespace Cli
