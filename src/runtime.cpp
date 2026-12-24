#include "runtime.h"
#include "infra/chatgpt/scanner.h"
#include "infra/agy/paths.h"
#include "app/attribution.h"
#include "infra/http/fleetcache.h"
#include "infra/http/hubclient.h"
#include "infra/paths.h"
#include "infra/plain/filelock.h"
#include "qtstd.h"
#include <QDir>
#include <QSysInfo>
#include <algorithm>
#include <chrono>

namespace {
Runtime::Providers builtIn() {
    Runtime::Providers providers;
    providers.push_back(std::make_unique<ClaudeProvider>());
    if (AgyPaths::installed())
        providers.push_back(std::make_unique<AgyProvider>());
    return providers;
}
}

Runtime::Runtime(const QString &providerId) : Runtime(builtIn(), providerId) {
    m_tokenOnly = providerId == toQt(tokenProvider());
}

std::string Runtime::tokenProvider() { return ChatGPTScanner::ProviderId; }

QStringList Runtime::usageIds() {
    auto ids = providerIds();
    if (!qEnvironmentVariableIsEmpty("ADJUTANT_STATE_DIR"))
        ids << toQt(tokenProvider());
    return ids;
}

ScanResult Runtime::scanTokens() {
    const auto state = qEnvironmentVariable("ADJUTANT_STATE_DIR");
    if (state.isEmpty())
        return {};
    ChatGPTScanner scanner(toStd(state), toStd(qEnvironmentVariable("ALLOT_PROJECT").trimmed()),
                           toStd(qEnvironmentVariable("ADJUTANT_WORKSPACE")),
                           toStd(qEnvironmentVariable("ALLOT_ACCOUNT")));
    UsageCursor cursor{m_store->offsets(), {}};
    return scanner.scanAll(cursor, [this](const ScanBatch &found) {
        ScanBatch batch = found;
        batch.provider = tokenProvider();
        return m_store->commit(batch);
    });
}

TokenReports Runtime::tokens() const { return tokenReports(*m_store, tokenProvider(), m_clock); }

Runtime::Runtime(Providers providers, const QString &providerId) : m_providers(std::move(providers)) {
    const auto chosen = std::find_if(m_providers.cbegin(), m_providers.cend(),
                                     [&providerId](const auto &each) { return each->info().id == providerId; });
    if (chosen != m_providers.cend())
        m_selected = static_cast<std::size_t>(chosen - m_providers.cbegin());
}

// Claude Code is always there; agy is offered once it looks installed.
QStringList Runtime::providerIds() {
    QStringList ids{toQt(ClaudeProvider::describe().id)};
    if (AgyPaths::installed())
        ids << toQt(AgyProvider::describe().id);
    return ids;
}

QString Runtime::defaultProviderId() { return toQt(ClaudeProvider::describe().id); }

std::vector<ProviderInfo> Runtime::declarations() { return {ClaudeProvider::describe(), AgyProvider::describe()}; }

bool Runtime::knows(const QString &id) { return providerIds().contains(id); }

QStringList Runtime::ids() const {
    QStringList list;
    list.reserve(static_cast<qsizetype>(m_providers.size()));
    for (const auto &each : m_providers)
        list << toQt(each->info().id);
    return list;
}

Provider *Runtime::provider(const QString &id) {
    const auto found = std::find_if(m_providers.cbegin(), m_providers.cend(),
                                    [&id](const auto &each) { return each->info().id == id; });
    return found != m_providers.cend() ? found->get() : nullptr;
}

bool Runtime::openSettings() {
    if (m_store)
        return true;
    m_store = std::make_unique<SqliteStore>();
    if (!m_store->ok()) {
        m_error = m_store->error();
        m_store.reset();
        return false;
    }
    if (m_tokenOnly)
        return true;
    m_budgetSettings.attach(m_store.get());
    // ALLOT_PROJECT names the project of the folder the agent runs in (a VM's
    // /workspace says nothing about which project it holds). A key is a name,
    // not a path: one that looks like a path is ignored.
    QString named = qEnvironmentVariable("ALLOT_PROJECT").trimmed();
    if (named.startsWith('/')) {
        qWarning("allot: ALLOT_PROJECT names a project, not a folder; ignoring %s", qPrintable(named));
        named.clear();
    }
    m_keys = std::make_unique<ProjectKeys>(
        m_workspaces, *m_store,
        ProjectKeys::Named{named.isEmpty() ? std::string()
                                           : provider().projects().canonical(toStd(QDir::currentPath())),
                           toStd(named)});
    return true;
}

bool Runtime::open(bool again) {
    if (!openSettings())
        return false;
    if (m_tokenOnly)
        return true;
    Provider &chosen = provider();
    // Keys an older version gave wrongly are put right first; when that can't
    // be done now, the next start tries again.
    const bool repaired = m_keys->repair(again);
    if (!repaired)
        qWarning("allot: some projects' names couldn't be checked; trying again next time");
    // Budgets, names and merges set before projects had keys move to them. If
    // they can be read but the move can't be stored, usage would count under
    // keys and budgets under paths, so nothing goes on until it can. (Budgets
    // that can't be read at all are each command's to report, as before.)
    // They wait for the repair: moved to a wrong key, they would stay there.
    Budgets current;
    if (repaired && m_budgets.load(current).ok()) {
        const BudgetEdit moved = m_budgets.rekey([this](const std::string &path) { return m_keys->of(path); });
        if (!moved.ok()) {
            m_error = "Can't move the budgets to project keys: " + toQt(moved.error.text);
            return false;
        }
    }
    m_reports = std::make_unique<ReportService>(chosen, *m_store, *m_store, m_names, m_clock);
    m_weeks = std::make_unique<WeekService>(chosen, *m_store, m_names, m_clock);
    m_readings = std::make_unique<ReadingService>(*m_store, chosen.info().id);
    m_sync = std::make_unique<SyncService>(chosen, *m_store, *m_readings, m_keys.get());
    // Whichever process notices a switch of the seat writes it down, at once.
    m_seats = std::make_unique<SeatService>(chosen, *m_store, *m_store, m_clock);
    m_seats->observe();
    m_alerts = std::make_unique<NotificationService>(chosen, *m_reports, *m_store, m_notifier);
    m_sessions = std::make_unique<SessionService>(
        chosen, SessionService::Services{*m_sync, *m_readings, *m_reports, m_budgets, m_keys.get()}, *m_store, m_clock);
    return true;
}

std::string Runtime::projectOf(const std::string &directory) {
    const std::string path = provider().projects().canonical(directory);
    return m_keys ? m_keys->of(path) : path;
}

std::optional<PushService::Report> Runtime::pushToHub(QString *problem) {
    const std::optional<HubConnection> connection = loadHubConnection(problem);
    if (!connection || !m_store)
        return std::nullopt;
    // What is pushed is named by project keys, never by this machine's paths.
    if (!m_tokenOnly)
        static_cast<void>(m_keys->keyAll());
    HttpHubClient hub(*connection);
    const Provider &chosen = provider();
    std::optional<Attribution> attribution;
    if (!m_tokenOnly)
        attribution.emplace(chosen.info(), *m_store, chosen.plan(), chosen.accounts());
    // ALLOT_MACHINE names this machine to the hub (a VM's agent name); else its host name.
    // A client certificate names it instead, so the push leaves it out.
    const QString named = qEnvironmentVariable("ALLOT_MACHINE").trimmed();
    const QString machine = named.isEmpty() ? QSysInfo::machineHostName() : named;
    // The daemon and a push by hand take turns: a short wait, then give up.
    Plain::PushLockFiles lock(toStd(Paths::stateDir()), std::chrono::seconds{5});
    PushService push({m_tokenOnly ? tokenProvider() : chosen.info().id,
                      connection->usesCertificate() ? std::string() : toStd(machine)},
                     lock, *m_store, hub, [&attribution](const std::string &session, std::int64_t ts) {
                         return attribution ? attribution->account(session, ts) : std::string();
                     });
    return push.push();
}

FleetViewService *Runtime::fleet(QString *problem) {
    if (m_fleet)
        return m_fleet.get();
    const std::optional<HubConnection> connection = loadHubConnection(problem);
    if (!connection)
        return nullptr;
    m_fleetSource = std::make_unique<HttpFleetSource>(*connection);
    m_fleetCache = std::make_unique<FleetCacheFiles>(QDir(Paths::stateDir()).filePath("fleet-cache"),
                                                     hubConnectionId(*connection));
    m_fleet = std::make_unique<FleetViewService>(*m_fleetSource, *m_fleetCache, m_clock);
    return m_fleet.get();
}
