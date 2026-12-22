#include "hubruntime.h"

#include "infra/paths.h"
#include "runtime.h"

HubRuntime::HubRuntime(const QString &path)
    : m_db(std::make_unique<SqliteStore>(path.isEmpty() ? Paths::hubDatabase() : path)) {
    if (!m_db->ok()) {
        m_error = m_db->error();
        return;
    }
    m_hub = std::make_unique<SqliteHub>(*m_db);
    m_budgets.attach(m_db.get());
    m_service = std::make_unique<HubService>(*m_hub, m_clock, Runtime::declarations(), Runtime::tokenProvider());
    m_reports =
        std::make_unique<FleetReports>(Runtime::declarations(), FleetReports::Stores{*m_hub, *m_hub, *m_db, m_budgets},
                                       m_names, m_clock, Runtime::tokenProvider());
}
