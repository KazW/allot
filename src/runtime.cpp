#include "runtime.h"

#include "infra/paths.h"

bool Runtime::open() {
    m_store = std::make_unique<SqliteStore>();
    if (!m_store->ok()) {
        m_error = m_store->error();
        m_store.reset();
        return false;
    }
    m_reports =
        std::make_unique<ReportService>(m_provider, *m_store, *m_store, m_readingSource, m_accounts, m_names, m_clock);
    m_scanner = std::make_unique<Scanner>(*m_store, Paths::claudeProjects());
    m_readings = std::make_unique<ReadingService>(*m_store);
    m_sync = std::make_unique<SyncService>(*m_scanner, *m_readings, m_readingSource, m_accounts);
    m_alerts = std::make_unique<NotificationService>(*m_reports, m_accounts, *m_store, m_notifier);
    m_sessions = std::make_unique<SessionService>(*m_sync, *m_readings, *m_store, *m_reports, m_budgets, m_accounts,
                                                  m_projects, m_clock);
    return true;
}
