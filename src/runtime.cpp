#include "runtime.h"
#include "qtstd.h"
#include <algorithm>

Runtime::Runtime() { m_providers.push_back(std::make_unique<ClaudeProvider>()); }

QStringList Runtime::providerIds() { return {toQt(ClaudeProvider::describe().id)}; }

Provider *Runtime::provider(const QString &id) {
    const auto found = std::find_if(m_providers.cbegin(), m_providers.cend(),
                                    [&id](const auto &each) { return each->info().id == id; });
    return found != m_providers.cend() ? found->get() : nullptr;
}

bool Runtime::open() {
    m_store = std::make_unique<SqliteStore>();
    if (!m_store->ok()) {
        m_error = m_store->error();
        m_store.reset();
        return false;
    }
    Provider &first = *m_providers.front();
    m_reports = std::make_unique<ReportService>(first, *m_store, *m_store, m_names, m_clock);
    m_weeks = std::make_unique<WeekService>(first, *m_store, m_names, m_clock);
    m_readings = std::make_unique<ReadingService>(*m_store, first.info().id);
    m_sync = std::make_unique<SyncService>(first, *m_store, *m_readings);
    m_alerts = std::make_unique<NotificationService>(first, *m_reports, *m_store, m_notifier);
    m_sessions = std::make_unique<SessionService>(
        first, SessionService::Services{*m_sync, *m_readings, *m_reports, m_budgets}, *m_store, m_clock);
    return true;
}
