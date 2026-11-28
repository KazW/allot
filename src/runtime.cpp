#include "runtime.h"

bool Runtime::open() {
    m_store = std::make_unique<SqliteStore>();
    if (!m_store->ok()) {
        m_error = m_store->error();
        m_store.reset();
        return false;
    }
    m_reports = std::make_unique<ReportService>(*m_store, *m_store, m_readingSource, m_clock);
    m_readings = std::make_unique<ReadingService>(*m_store);
    m_sessions = std::make_unique<SessionService>(*m_store);
    return true;
}
