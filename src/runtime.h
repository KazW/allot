#pragma once

#include "app/budgetservice.h"
#include "app/fleetviewservice.h"
#include "app/notificationservice.h"
#include "app/projectkeys.h"
#include "app/projectnames.h"
#include "app/pushservice.h"
#include "app/readingservice.h"
#include "app/reportservice.h"
#include "app/seatservice.h"
#include "app/sessionservice.h"
#include "app/weekservice.h"
#include "app/syncservice.h"
#include "domain/provider.h"
#include "infra/agy/provider.h"
#include "infra/claude/provider.h"
#include "infra/sqlite/budgetsettings.h"
#include "infra/notify/notifysend.h"
#include "infra/sqlite/store.h"
#include "infra/system/clock.h"
#include "infra/workspace/gitworkspace.h"

#include <QString>
#include <QStringList>
#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

// The composition root: the one place that names both the services and the
// adapters, and plugs the adapters into the ports the services need. Each
// thread that works on allot's data makes its own Runtime, since the
// database connection inside belongs to the thread that opened it.
//
// Providers are built here too: adding one is a class that implements
// Provider and a line in builtIn(); no service or window changes. A Runtime
// knows every provider but its services work for one, the selected one
// (Claude unless told otherwise); a caller that serves several providers
// makes one Runtime per provider.
class Runtime {
  public:
    using Providers = std::vector<std::unique_ptr<Provider>>;

    // The built-in providers, with the one named by providerId selected. An
    // empty or unknown id selects the default; check with knows() first when
    // the id comes from a user.
    explicit Runtime(const QString &providerId = {});
    // The same over providers of the caller's making (the first is the
    // default), so a test can register one that isn't built in.
    Runtime(Providers providers, const QString &providerId);

    // The ids of the built-in providers, default first, for commands that name one.
    static QStringList providerIds();
    // Token ledgers participate in sync and push, not plan services or the UI.
    static QStringList usageIds();
    static std::string tokenProvider();
    ScanResult scanTokens();
    [[nodiscard]] TokenReports tokens() const;
    [[nodiscard]] bool tokenOnly() const { return m_tokenOnly; }
    // The provider that is used when none is named.
    static QString defaultProviderId();
    // What every provider allot can work with declares, installed here or not:
    // a hub takes in the usage of agents that run on other machines.
    static std::vector<ProviderInfo> declarations();
    // Whether there is a built-in provider with this id.
    static bool knows(const QString &id);
    // The ids of the providers this runtime holds.
    [[nodiscard]] QStringList ids() const;

    // Opens allot's database, which the services need. False, with the reason
    // in error(), when it can't be. `again` goes over the project keys once
    // more: the daemon does when it starts, as the one it replaces (an older
    // version, until then) may have given wrong ones since they were repaired.
    [[nodiscard]] bool open(bool again = false);
    // Opens only what the budgets and project keys need (the database), for a
    // caller that edits budgets without running the services: the window's
    // own thread. open() does this first; doing it twice is harmless.
    [[nodiscard]] bool openSettings();
    [[nodiscard]] const QString &error() const { return m_error; }

    // The provider the services work for, and what it declares.
    Provider &provider() { return *m_providers[m_selected]; }
    [[nodiscard]] const Provider &provider() const { return *m_providers[m_selected]; }
    [[nodiscard]] const ProviderInfo &info() const { return m_providers[m_selected]->info(); }
    // A provider by id; null when there is none.
    Provider *provider(const QString &id);

    // Everything below needs open() to have succeeded.
    SyncService &sync() { return *m_sync; }
    ReportService &reports() { return *m_reports; }
    WeekService &weeks() { return *m_weeks; }
    ReadingService &readings() { return *m_readings; }
    SessionService &sessions() { return *m_sessions; }
    Clock &clock() { return m_clock; }
    NotificationService &alerts() { return *m_alerts; }
    // The budgets file needs no database, so this works before open().
    BudgetService &budgets() { return m_budgets; }
    [[nodiscard]] const ProjectNames &names() const { return m_names; }
    // The project a directory is counted under: its project's key once the
    // database is open, its project's path before.
    [[nodiscard]] std::string projectOf(const std::string &directory);
    // Pushes the provider's new rows to the hub this machine is connected to
    // (allot hub connect). None when there is no hub, or (with the reason in
    // problem) when the connection can't be read. Needs open().
    [[nodiscard]] std::optional<PushService::Report> pushToHub(QString *problem);
    // The fleet as the hub this machine is connected to sees it, with its last
    // answers kept for when it can't be reached. Null when there is no hub, or
    // (with the reason in problem) when the connection can't be read. Needs no
    // database.
    [[nodiscard]] FleetViewService *fleet(QString *problem);

  private:
    bool m_tokenOnly = false;
    SystemClock m_clock;
    NotifySend m_notifier;
    Providers m_providers;
    std::size_t m_selected = 0;
    GitWorkspace m_workspaces;
    ProjectNames m_names{m_workspaces};
    // Kept in the database: attached once it is open.
    BudgetSettings m_budgetSettings;
    BudgetService m_budgets{m_budgetSettings};
    QString m_error;
    std::unique_ptr<SqliteStore> m_store;
    std::unique_ptr<ProjectKeys> m_keys;
    std::unique_ptr<ReportService> m_reports;
    std::unique_ptr<WeekService> m_weeks;
    std::unique_ptr<ReadingService> m_readings;
    std::unique_ptr<SyncService> m_sync;
    std::unique_ptr<SeatService> m_seats;
    std::unique_ptr<NotificationService> m_alerts;
    std::unique_ptr<SessionService> m_sessions;
    std::unique_ptr<FleetSource> m_fleetSource;
    std::unique_ptr<FleetCache> m_fleetCache;
    std::unique_ptr<FleetViewService> m_fleet;
};
