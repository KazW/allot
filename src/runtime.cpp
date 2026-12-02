#include "runtime.h"
#include "qtstd.h"

Runtime::Runtime() { m_providers.push_back(std::make_unique<ClaudeProvider>()); }

QStringList Runtime::providerIds() { return {toQt(ClaudeProvider::describe().id)}; }

Provider *Runtime::provider(const QString &id) {
    for (const auto &provider : m_providers)
        if (provider->info().id == id)
            return provider.get();
    return nullptr;
}

bool Runtime::open() {
    m_store = std::make_unique<SqliteStore>();
    if (!m_store->ok()) {
        m_error = m_store->error();
        m_store.reset();
        return false;
    }
    Provider &provider = *m_providers.front();
    m_reports = std::make_unique<ReportService>(provider, *m_store, *m_store, m_names, m_clock);
    m_weeks = std::make_unique<WeekService>(provider, *m_store, m_names, m_clock);
    m_readings = std::make_unique<ReadingService>(*m_store, provider.info().id);
    m_sync = std::make_unique<SyncService>(provider, *m_store, *m_readings);
    m_alerts = std::make_unique<NotificationService>(provider, *m_reports, *m_store, m_notifier);
    m_sessions = std::make_unique<SessionService>(
        provider, SessionService::Services{*m_sync, *m_readings, *m_reports, m_budgets}, *m_store, m_clock);
    return true;
}
