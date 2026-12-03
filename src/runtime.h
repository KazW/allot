#pragma once

#include "app/budgetservice.h"
#include "app/notificationservice.h"
#include "app/projectnames.h"
#include "app/readingservice.h"
#include "app/reportservice.h"
#include "app/sessionservice.h"
#include "app/weekservice.h"
#include "app/syncservice.h"
#include "domain/provider.h"
#include "infra/claude/provider.h"
#include "infra/config/budgetfile.h"
#include "infra/notify/notifysend.h"
#include "infra/sqlite/store.h"
#include "infra/system/clock.h"
#include "infra/workspace/gitworkspace.h"

#include <QString>
#include <QStringList>
#include <memory>

// The composition root: the one place that names both the services and the
// adapters, and plugs the adapters into the ports the services need. Each
// thread that works on allot's data makes its own Runtime, since the
// database connection inside belongs to the thread that opened it.
//
// Providers are built here too: adding one is a class that implements
// Provider and a line in providers(); no service or window changes.
class Runtime {
  public:
    Runtime();

    // The ids of the providers there are, for commands that name one.
    static QStringList providerIds();

    // Opens allot's database, which the services need. False, with the reason
    // in error(), when it can't be.
    [[nodiscard]] bool open();
    [[nodiscard]] const QString &error() const { return m_error; }

    // The provider the services work for, and what it declares.
    Provider &provider() { return *m_providers.front(); }
    [[nodiscard]] const Provider &provider() const { return *m_providers.front(); }
    [[nodiscard]] const ProviderInfo &info() const { return m_providers.front()->info(); }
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

  private:
    SystemClock m_clock;
    NotifySend m_notifier;
    std::vector<std::unique_ptr<Provider>> m_providers;
    GitWorkspace m_workspaces;
    ProjectNames m_names{m_workspaces};
    BudgetFile m_budgetFile;
    BudgetService m_budgets{m_budgetFile};
    QString m_error;
    std::unique_ptr<SqliteStore> m_store;
    std::unique_ptr<ReportService> m_reports;
    std::unique_ptr<WeekService> m_weeks;
    std::unique_ptr<ReadingService> m_readings;
    std::unique_ptr<SyncService> m_sync;
    std::unique_ptr<NotificationService> m_alerts;
    std::unique_ptr<SessionService> m_sessions;
};
