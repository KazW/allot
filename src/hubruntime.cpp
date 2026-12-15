#include "hubruntime.h"

#include "infra/paths.h"

HubRuntime::HubRuntime(const QString &path)
    : m_db(std::make_unique<SqliteStore>(path.isEmpty() ? Paths::hubDatabase() : path)) {
    if (!m_db->ok()) {
        m_error = m_db->error();
        return;
    }
    m_hub = std::make_unique<SqliteHub>(*m_db);
    m_service = std::make_unique<HubService>(*m_hub, m_clock);
}
