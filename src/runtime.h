#pragma once

#include "app/budgetservice.h"
#include "app/notificationservice.h"
#include "app/projectnames.h"
#include "app/readingservice.h"
#include "app/reportservice.h"
#include "app/sessionservice.h"
#include "app/syncservice.h"
#include "infra/claude/provider.h"
#include "infra/claude/scanner.h"
#include "infra/claude/accounts.h"
#include "infra/config/budgetfile.h"
#include "infra/notify/notifysend.h"
#include "infra/omarchy/usage.h"
#include "infra/sqlite/store.h"
#include "infra/system/clock.h"
#include "infra/workspace/gitworkspace.h"
#include "infra/claude/projects.h"
#include "infra/claude/setup.h"

#include <QString>
#include <memory>

// The composition root: the one place that names both the services and the
// adapters, and plugs the adapters into the ports the services need. Each
// thread that works on allot's data makes its own Runtime, since the
// database connection inside belongs to the thread that opened it.
class Runtime {
  public:
    Runtime() = default;

    // Opens allot's database, which the services need. False, with the reason
    // in error(), when it can't be.
    [[nodiscard]] bool open();
    [[nodiscard]] QString error() const { return m_error; }

    // Everything below needs open() to have succeeded.
    SyncService &sync() { return *m_sync; }
    ReportService &reports() { return *m_reports; }
    ReadingService &readings() { return *m_readings; }
    SessionService &sessions() { return *m_sessions; }
    Clock &clock() { return m_clock; }
    [[nodiscard]] const ProviderInfo &provider() const { return m_provider; }
    // The budgets file needs no database, so this works before open().
    NotificationService &alerts() { return *m_alerts; }
    [[nodiscard]] const AccountSource &accounts() const { return m_accounts; }
    [[nodiscard]] const ProjectNames &names() const { return m_names; }
    ProjectResolver &projects() { return m_projects; }
    AgentSetup &agentSetup() { return m_setup; }
    BudgetService &budgets() { return m_budgets; }

  private:
    ProviderInfo m_provider = ClaudeProvider::info();
    SystemClock m_clock;
    OmarchyUsage m_readingSource;
    NotifySend m_notifier;
    ClaudeAccounts m_accounts;
    ClaudeProjects m_projects;
    ClaudeSetup m_setup;
    GitWorkspace m_workspaces;
    ProjectNames m_names{m_workspaces};
    BudgetFile m_budgetFile;
    BudgetService m_budgets{m_budgetFile};
    QString m_error;
    std::unique_ptr<SqliteStore> m_store;
    std::unique_ptr<ReportService> m_reports;
    std::unique_ptr<Scanner> m_scanner;
    std::unique_ptr<ReadingService> m_readings;
    std::unique_ptr<SyncService> m_sync;
    std::unique_ptr<NotificationService> m_alerts;
    std::unique_ptr<SessionService> m_sessions;
};
