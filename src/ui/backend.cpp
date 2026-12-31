#include "ui/backend.h"

#include "app/reportservice.h"
#include "infra/paths.h"
#include "runtime.h"
#include "qtstd.h"
#include "budgettext.h"
#include "qtjson.h"
#include "setuptext.h"
#include "reportjson.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QUrl>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QMetaObject>
#include <QPointer>
#include <QSettings>
#include <QtConcurrent/QtConcurrentRun>
#include <chrono>
#include <cstdint>
#include <algorithm>
#include <iterator>
#include <utility>

Backend::Backend(const QString &providerId, QObject *parent) : QObject(parent), m_providers(Runtime::providerIds()) {
    useProvider(providerId);
    QString hubProblem;
    m_hubConfigured = m_runtime->fleet(&hubProblem) != nullptr;
    // With a hub, the window opens on the fleet unless this machine was chosen last.
    const QString savedScope = QSettings("allot", "window").value("scope").toString();
    m_fleet = m_hubConfigured && savedScope != "local";
    connect(&m_watcher, &QFutureWatcher<QJsonObject>::finished, this, [this] {
        m_busy = false;
        Q_EMIT busyChanged();
        // A report asked for before a switch of provider, scope or account is stale.
        if (m_requested == m_selection) {
            const QJsonObject report = m_watcher.result();
            apply(report);
            if (!report.contains("error"))
                m_wanted = m_account;
        } else {
            m_again = true;
        }
        if (m_again) {
            m_again = false;
            read(std::exchange(m_againLive, false) ? FleetReadPolicy::ForceLive : FleetReadPolicy::PreferFresh);
        }
    });
    m_timer.setInterval(std::chrono::seconds{20});
    connect(&m_timer, &QTimer::timeout, this, &Backend::refresh);
    m_timer.start();
    refreshIntegration();
    loadLimits();
    showKeptFleet();
    read(FleetReadPolicy::PreferFresh);
}

void Backend::useProvider(const QString &providerId) {
    ++m_selection;
    m_runtime = std::make_unique<Runtime>(providerId);
    // The budgets live in the database: this thread opens it to edit them
    // (the refresh opens its own on its worker thread).
    if (!m_runtime->openSettings())
        Q_EMIT message(tr("Can't open allot's database: %1").arg(m_runtime->error()));
    m_history = std::make_unique<BudgetHistory>(m_runtime->budgets());
    m_account = toQt(m_runtime->provider().accounts().accounts().active());
    m_wanted = m_account;
}

QVariantList Backend::providers() const {
    QVariantList list;
    for (const QString &id : m_providers) {
        const Runtime other(id);
        list.append(
            QVariantMap{{"id", id}, {"name", toQt(other.info().name)}, {"planName", toQt(other.info().planName)}});
    }
    return list;
}

void Backend::stepProvider(int step) {
    const auto count = static_cast<int>(m_providers.size());
    if (count < 2)
        return;
    const int at = static_cast<int>(m_providers.indexOf(toQt(m_runtime->info().id)));
    selectProvider(m_providers.at((((at + step) % count) + count) % count));
}

void Backend::selectProvider(const QString &id) {
    if (id == toQt(m_runtime->info().id) || !m_providers.contains(id))
        return;
    useProvider(id);
    // What is kept of the fleet replaces it before the next frame, so nothing blank is drawn.
    clearReport();
    showKeptFleet();
    Q_EMIT providerChanged();
    Q_EMIT accountChanged();
    Q_EMIT weekChanged();
    Q_EMIT historyChanged();
    refreshIntegration();
    loadLimits();
    read(FleetReadPolicy::PreferFresh);
}

void Backend::clearReport() {
    m_week = 0;
    m_weekInfo.clear();
    m_projects.clear();
    m_windows.clear();
    m_loaded = false;
    m_fleetStale = false;
    m_fleetFetchedAt.clear();
    m_fleetProblem.clear();
    m_fleetMachines.clear();
    m_fleetAccounts.clear();
    // The report first, so no row outlives the windows it was drawn against.
    Q_EMIT reportChanged();
    Q_EMIT fleetChanged();
}

void Backend::setScope(const QString &wanted) {
    const bool fleet = m_hubConfigured && wanted == "fleet";
    if (fleet == m_fleet)
        return;
    m_fleet = fleet;
    ++m_selection;  // a report in flight was asked for the other scope
    QSettings("allot", "window").setValue("scope", scope());
    if (!fleet)
        m_account = toQt(m_runtime->provider().accounts().accounts().active());
    m_wanted = m_account;
    // Nothing read for one scope may show as the other's, even if the hub can't be reached.
    clearReport();
    setProblem({});
    showKeptFleet();
    Q_EMIT scopeChanged();
    Q_EMIT weekChanged();
    Q_EMIT accountChanged();
    read(FleetReadPolicy::PreferFresh);
}

QVariantList Backend::accounts() const {
    // This machine's accounts are never the fleet's, even while the fleet lists none.
    if (m_fleet) {
        QVariantList list;
        list.reserve(m_fleetAccounts.size());
        for (const QString &id : m_fleetAccounts)
            list.append(QVariantMap{{"id", id}, {"label", id}, {"name", id}, {"active", id == m_account}});
        return list;
    }
    const Accounts a = m_runtime->provider().accounts().accounts();
    QVariantList list;
    for (const auto &entry : a.all()) {
        QVariantMap o = accountJson(entry).toVariantMap();
        o.insert("active", entry.id == a.active());
        list.append(o);
    }
    return list;
}

void Backend::setAccount(const QString &id) {
    // The one shown may stand in for another still being read: chosen, it stays.
    if (id == m_account && id == m_wanted)
        return;
    m_account = id;
    m_wanted = id;
    ++m_selection;  // a report in flight is another account's
    if (m_fleet) {
        // The account left goes, its tab stays; what is kept of this one is drawn in its place.
        dropFleet(QJsonArray::fromStringList(m_fleetAccounts));
        showKeptFleet();
    }
    Q_EMIT accountChanged();
    read(FleetReadPolicy::PreferFresh);
}

void Backend::nextAccount() {
    const QVariantList all = accounts();
    for (qsizetype i = 0; i < all.size(); ++i)
        if (all[i].toMap().value("id").toString() == m_account) {
            setAccount(all[(i + 1) % all.size()].toMap().value("id").toString());
            return;
        }
    if (!all.isEmpty())
        setAccount(all.front().toMap().value("id").toString());
}

void Backend::earlierWeek() {
    if (m_fleet)
        return;
    if (m_week < 0 && !m_weekInfo.value("hasEarlier").toBool())
        return;
    --m_week;
    Q_EMIT weekChanged();
    refresh();
}

void Backend::laterWeek() {
    if (m_week >= 0)
        return;
    ++m_week;
    Q_EMIT weekChanged();
    refresh();
}

namespace {

QString iso(std::int64_t ms) { return QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODate); }

// The fleet's report for the account selected (or the one the fleet picks
// when it hasn't that one), with its freshness under "fleet"; or
// `{"error": ...}`. Unless the policy is CacheOnly it may ask the hub, so it
// runs on a worker thread. The runtime is a new one each time: the hub may
// have changed since the last.
QJsonObject loadFleetReport(const QString &providerId, const QString &selected, FleetReadPolicy policy) {
    Runtime runtime(providerId);
    QString problem;
    FleetViewService *fleet = runtime.fleet(&problem);
    if (!fleet)
        return {{"error", problem.isEmpty() ? QStringLiteral("No hub") : problem}};
    const std::string provider = runtime.info().id;
    const FleetViewService::Accounts accounts = fleet->accounts(provider, policy);
    std::string account = toStd(selected);
    if (std::find(accounts.accounts.begin(), accounts.accounts.end(), account) == accounts.accounts.end())
        account = FleetViewService::pick(accounts.accounts, account);
    QJsonArray list;
    for (const std::string &id : accounts.accounts)
        list.append(toQt(id));
    if (account.empty())
        return {{"error", accounts.ok ? QCoreApplication::translate("Backend", "The hub has no account of %1 yet")
                                            .arg(toQt(runtime.info().name))
                                      : toQt(accounts.error)}};
    const FleetViewService::View view = fleet->status(provider, account, policy);
    if (!view.ok)
        return {{"error", toQt(view.error)}, {"accounts", list}};
    QJsonObject report = QJsonDocument::fromJson(QByteArray::fromStdString(view.payload)).object();
    report.insert("fleet", QJsonObject{{"stale", view.stale},
                                       {"fetchedAt", iso(view.fetchedAt)},
                                       {"error", view.stale ? toQt(view.error) : QString()},
                                       {"account", toQt(account)},
                                       {"accounts", list},
                                       {"machines", report.value("machines")}});
    return report;
}

// The report the window shows, or `{"error": ...}`. Runs on a worker thread,
// with its own runtime and database connection.
QJsonObject loadReport(const QString &providerId, const QString &selected, int weekIndex,
                       const ScanProgress &progress) {
    Runtime runtime(providerId);
    if (!runtime.open())
        return {{"error", runtime.error()}};
    runtime.sync().refresh(progress);
    Budgets budgets;
    if (const Outcome loaded = runtime.budgets().load(budgets); !loaded.ok())
        return {{"error", toQt(loaded.error)}};
    if (weekIndex < 0) {
        const WeekReport past = runtime.weeks().build(budgets, {toStd(selected), {weekIndex, 0}});
        return past.ok() ? QJsonObject{{"past", weekReportJson(past)}} : QJsonObject{{"error", toQt(past.error)}};
    }
    return reportJson(runtime.reports().build(budgets, {toStd(selected)}));
}

}  // namespace

void Backend::postProgress(const QPointer<Backend> &self, std::int64_t done, std::int64_t total) {
    QMetaObject::invokeMethod(
        self.data(),
        [self, done, total] {
            Backend *backend = self.data();
            if (backend && total > 0) {
                backend->m_progress = static_cast<double>(done) / static_cast<double>(total);
                Q_EMIT backend->busyChanged();
            }
        },
        Qt::QueuedConnection);
}

void Backend::showKeptFleet() {
    if (!m_fleet)
        return;
    const QJsonObject kept = loadFleetReport(toQt(m_runtime->info().id), m_wanted, FleetReadPolicy::CacheOnly);
    if (kept.contains("error"))
        return;
    // An account chosen from the tabs is never stood in for by another.
    const QString shown = kept.value("fleet").toObject().value("account").toString();
    if (m_fleetAccounts.contains(m_wanted) && shown != m_wanted)
        return;
    apply(kept);
}

void Backend::read(FleetReadPolicy policy) {
    if (m_busy) {
        m_again = true;
        m_againLive = m_againLive || policy == FleetReadPolicy::ForceLive;
        return;
    }
    m_busy = true;
    m_progress = 0;
    Q_EMIT busyChanged();
    const QPointer<Backend> self(this);
    const QString selected = m_fleet ? m_wanted : m_account;
    const QString providerId = toQt(m_runtime->info().id);
    m_requested = m_selection;
    const int weekIndex = m_week;
    if (m_fleet) {
        m_watcher.setFuture(QtConcurrent::run(
            [selected, providerId, policy]() -> QJsonObject { return loadFleetReport(providerId, selected, policy); }));
        return;
    }
    // The first run reads every transcript (gigabytes on a busy machine), so
    // it happens on a worker thread with its own database connection and
    // reports progress back.
    m_watcher.setFuture(QtConcurrent::run([self, selected, weekIndex, providerId]() -> QJsonObject {
        return loadReport(providerId, selected, weekIndex,
                          [self](std::int64_t done, std::int64_t total) { postProgress(self, done, total); });
    }));
    refreshIntegration();
}

namespace {

// Whether the project is worth listing: it did something this week or has a
// budget of its own.
bool listedProject(const QJsonArray &declaredList, const QJsonObject &p) {
    bool active = false;
    bool budgeted = false;
    for (const auto &declared : declaredList) {
        const QJsonObject usage = p.value(declared.toObject().value("id").toString()).toObject();
        if (declared.toObject().value("primary").toBool())
            active = usage.value("tokens").toObject().value("total").toDouble() > 0;
        // The default budget holds every project: it lists none of them.
        budgeted = budgeted || (!usage.value("budget").isNull() && usage.value("budgetKind").toString() != "default");
    }
    return active || budgeted;
}

// Projects that did nothing this week and have no budget stay out of the
// list; they'd only push the active ones down.
QVariantList listedProjects(const QJsonObject &report) {
    QVariantList projectList;
    const auto valueList = report.value("projects").toArray();
    const auto declaredList = report.value("windows").toArray();
    projectList.reserve(valueList.size());
    for (const auto &value : valueList) {
        const QJsonObject p = value.toObject();
        if (listedProject(declaredList, p))
            projectList.append(p.toVariantMap());
    }
    return projectList;
}

// Each window's own record, with what the provider says it is.
QVariantList windowRecords(const QJsonObject &report) {
    QVariantList records;
    const auto windowList = report.value("windows").toArray();
    records.reserve(windowList.size());
    for (const auto &value : windowList) {
        const QJsonObject declared = value.toObject();
        QJsonObject window = report.value(declared.value("id").toString()).toObject();
        for (auto it = declared.begin(); it != declared.end(); ++it)
            window.insert(it.key(), it.value());
        records.append(window.toVariantMap());
    }
    return records;
}

}  // namespace

void Backend::apply(const QJsonObject &report) {
    if (report.contains("error")) {
        if (m_fleet)
            dropFleet(report.value("accounts").toArray());
        setProblem(report.value("error").toString());
        return;
    }
    setProblem({});
    if (report.contains("fleet"))
        applyFleet(report.value("fleet").toObject());
    if (report.contains("past")) {
        applyPast(report.value("past").toObject());
        return;
    }
    if (!m_weekInfo.isEmpty()) {
        m_weekInfo.clear();
    }
    m_projects = listedProjects(report);
    m_windows = windowRecords(report);
    loadLimits();
    m_loaded = true;
    Q_EMIT reportChanged();
}

namespace {
QStringList idList(const QJsonArray &ids) {
    QStringList list;
    list.reserve(ids.size());
    for (const auto &id : ids)
        list << id.toString();
    return list;
}
}  // namespace

void Backend::dropFleet(const QJsonArray &listed) {
    const QStringList list = idList(listed);
    const bool accountsChanged = list != m_fleetAccounts;
    if (m_loaded)
        clearReport();
    m_fleetAccounts = list;
    if (accountsChanged)
        Q_EMIT accountChanged();
}

void Backend::applyFleet(const QJsonObject &meta) {
    m_fleetStale = meta.value("stale").toBool();
    m_fleetFetchedAt = meta.value("fetchedAt").toString();
    m_fleetProblem = meta.value("error").toString();
    m_fleetMachines = meta.value("machines").toArray().toVariantList();
    const QStringList list = idList(meta.value("accounts").toArray());
    const QString shown = meta.value("account").toString();
    const bool accountsChanged = list != m_fleetAccounts || shown != m_account;
    m_fleetAccounts = list;
    m_account = shown;
    Q_EMIT fleetChanged();
    if (accountsChanged)
        Q_EMIT accountChanged();
}

void Backend::applyPast(const QJsonObject &past) {
    const QString id = past.value("window").toString();
    const bool known = past.value("known").toBool();
    QVariantList projectList;
    const auto valueList = past.value("projects").toArray();
    projectList.reserve(valueList.size());
    for (const auto &value : valueList) {
        const QJsonObject p = value.toObject();
        // A week without readings has no share of the plan: each project shows
        // its share of the week's tokens instead, drawn as the whole window.
        const QJsonValue share = known ? p.value("percent") : p.value("tokenShare");
        const QJsonObject usage{{"percent", share},
                                {"budget", QJsonValue()},
                                {"budgetFollows", QJsonValue()},
                                {"state", "none"},
                                {"tokens", p.value("tokens")}};
        projectList.append(QJsonObject{
            {"path", p.value("path")},
            {"name", p.value("name")},
            {"merged", p.value("merged")},
            {"byModel", p.value("byModel")},
            {id, usage}}.toVariantMap());
    }
    m_projects = projectList;
    const QJsonObject window{
        {"id", id},
        {"label", past.value("label")},
        {"primary", true},
        {"listed", true},
        {"known", true},
        {"percent", known ? past.value("percent") : QJsonValue(projectList.isEmpty() ? 0 : 100)},
        {"elsewhere", past.value("elsewhere")},
        {"resetsAt", QJsonValue()},
        {"calibration", QJsonObject{{"calibrated", past.value("calibrated")}, {"steps", 0}, {"error", 0}}}};
    m_windows = QVariantList{window.toVariantMap()};
    m_weekInfo = {{"offset", past.value("offset").toInt()},
                  {"start", past.value("start").toString()},
                  {"end", past.value("end").toString()},
                  {"hasEarlier", past.value("hasEarlier").toBool()},
                  {"known", known},
                  {"calibrated", past.value("calibrated").toBool()}};
    m_loaded = true;
    Q_EMIT reportChanged();
}

void Backend::setProblem(const QString &text) {
    if (text == m_problem)
        return;
    m_problem = text;
    Q_EMIT problemChanged();
}

QVariantMap Backend::provider() const {
    const ProviderInfo &info = m_runtime->info();
    return {{"id", toQt(info.id)}, {"name", toQt(info.name)}, {"planName", toQt(info.planName)}};
}

void Backend::refreshIntegration() {
    const SetupStatus status = m_runtime->provider().integration().status();
    const QVariantMap current = setupStatusJson(status).toVariantMap();
    const QString parts = setuptext::allParts(status);
    const QString missing = setuptext::partList(status, false);
    if (current != m_integration || parts != m_setupParts || missing != m_setupMissing) {
        m_integration = current;
        m_setupParts = parts;
        m_setupMissing = missing;
        Q_EMIT integrationChanged();
    }
}

bool Backend::readOnly() {
    if (m_fleet)
        Q_EMIT message(tr("The fleet is read-only: budgets are edited on this machine."));
    return m_fleet;
}

bool Backend::finish(const BudgetEdit &edit) {
    if (!edit.ok()) {
        setProblem(budgetErrorText(edit.error));
        return false;
    }
    if (!edit.changed)
        return true;
    m_history->record(edit.before);
    Q_EMIT historyChanged();
    loadLimits();
    refresh();
    return true;
}

bool Backend::setBudget(const QString &project, const QVariantMap &shares) {
    if (readOnly())
        return false;
    // The editor shows the windows it changes; the project's shares in any
    // other window (another provider's) are left as they are.
    ShareChanges changed;
    for (auto it = shares.begin(); it != shares.end(); ++it) {
        const double share = it.value().toDouble();
        changed.insert_or_assign(toStd(it.key()), share > 0 ? share : -1);
    }
    return finish(m_runtime->budgets().changeShares(toStd(project), changed));
}

void Backend::loadLimits() {
    Budgets budgets;
    if (!m_runtime->budgets().load(budgets).ok())
        return;
    const auto shares = [](const Budget &budget) {
        QVariantMap map;
        for (const auto &[window, percent] : budget.shares)
            map.insert(toQt(window), percent);
        return map;
    };
    QStringList users;
    users.reserve(static_cast<qsizetype>(budgets.reserveUsers().size()));
    for (const std::string &user : budgets.reserveUsers())
        users << toQt(user);
    users.sort();
    const QVariantMap limitMap{
        {"default", shares(budgets.defaultBudget())}, {"reserve", shares(budgets.reserve())}, {"reserveUsers", users}};
    if (limitMap != m_limits) {
        m_limits = limitMap;
        Q_EMIT limitsChanged();
    }
}

bool Backend::setLimits(const QVariantMap &defaultShares, const QVariantMap &reserveShares) {
    if (readOnly())
        return false;
    const auto changes = [](const QVariantMap &shares) {
        ShareChanges changed;
        for (auto it = shares.begin(); it != shares.end(); ++it) {
            const double share = it.value().toDouble();
            changed.insert_or_assign(toStd(it.key()), share > 0 ? share : -1);
        }
        return changed;
    };
    return finish(m_runtime->budgets().changeLimits(changes(defaultShares), changes(reserveShares)));
}

bool Backend::setReserveUser(const QString &project, bool allowed) {
    return !readOnly() && finish(m_runtime->budgets().setReserveUser(toStd(project), allowed));
}

QString Backend::projectFolder(const QString &text) {
    QString path = text.trimmed();
    if (path.startsWith("file://"))
        path = QUrl(path).toLocalFile();
    if (path == "~" || path.startsWith("~/"))
        path = QDir::homePath() + path.mid(1);
    if (path.isEmpty())
        return {};
    const QFileInfo info(path);
    if (!info.isDir()) {
        Q_EMIT message(tr("%1 isn't a folder.").arg(path));
        return {};
    }
    return toQt(m_runtime->projectOf(toStd(info.absoluteFilePath())));
}

bool Backend::clearBudget(const QString &project) {
    return !readOnly() && finish(m_runtime->budgets().clearBudget(toStd(project)));
}

bool Backend::rename(const QString &project, const QString &name) {
    return !readOnly() && finish(m_runtime->budgets().rename(toStd(project), toStd(name.trimmed())));
}

bool Backend::merge(const QString &from, const QString &into) {
    if (readOnly())
        return false;
    const MergeEdit merged = m_runtime->budgets().merge(toStd(from), toStd(into));
    const bool ok = finish(merged.edit);
    if (ok && merged.bothBudgeted)
        Q_EMIT message(
            tr("Both projects had budgets: the target's applies, and the other's comes back if you split them."));
    return ok;
}

bool Backend::unmerge(const QString &from) { return !readOnly() && finish(m_runtime->budgets().unmerge(toStd(from))); }

void Backend::undo() {
    if (!m_history->canUndo() || readOnly())
        return;
    const BudgetEdit edit = m_history->undo();
    if (!edit.ok())
        setProblem(budgetErrorText(edit.error));
    Q_EMIT historyChanged();
    loadLimits();
    refresh();
}

void Backend::redo() {
    if (!m_history->canRedo() || readOnly())
        return;
    const BudgetEdit edit = m_history->redo();
    if (!edit.ok())
        setProblem(budgetErrorText(edit.error));
    Q_EMIT historyChanged();
    loadLimits();
    refresh();
}

void Backend::connectAgent() {
    Integration &agent = m_runtime->provider().integration();
    const SetupResult result = agent.connect({toStd(QCoreApplication::applicationFilePath()), false});
    if (!result.ok())
        setProblem(toQt(result.error));
    else
        Q_EMIT message(tr("Connected to %1. New sessions get: %2.")
                           .arg(toQt(m_runtime->info().name), setuptext::partList(agent.status(), true)));
    refreshIntegration();
}

// The window formats with the language's separators; the CLI stays in the
// C locale so scripts can parse it.
QString Backend::tokens(double count) const {
    const QLocale locale;
    for (const auto &[size, suffix] : {std::pair<double, const char *>{1e9, "B"}, {1e6, "M"}, {1e3, "K"}})
        if (count >= size)
            return locale.toString(count / size, 'f', size == 1e3 ? 0 : 1) + QLatin1String(suffix);
    return locale.toString(static_cast<std::int64_t>(count));
}
