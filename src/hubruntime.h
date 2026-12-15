#pragma once

#include "app/fleetreports.h"
#include "app/hubservice.h"
#include "app/projectnames.h"
#include "infra/sqlite/hubstore.h"
#include "infra/sqlite/store.h"
#include "infra/system/clock.h"
#include "infra/workspace/gitworkspace.h"

#include <QString>
#include <memory>

// The hub's composition root: its database and the service over it. The hub
// reads no transcripts and runs no provider; it only keeps what machines push.
class HubRuntime {
  public:
    // Opens the hub's database at `path` (Paths::hubDatabase() when empty).
    explicit HubRuntime(const QString &path = {});

    [[nodiscard]] bool ok() const { return m_error.isEmpty(); }
    [[nodiscard]] const QString &error() const { return m_error; }
    [[nodiscard]] SqliteHub &store() { return *m_hub; }
    [[nodiscard]] HubService &service() { return *m_service; }
    [[nodiscard]] const FleetReports &reports() const { return *m_reports; }
    [[nodiscard]] const SystemClock &clock() const { return m_clock; }

  private:
    SystemClock m_clock;
    GitWorkspace m_workspaces;
    ProjectNames m_names{m_workspaces};
    QString m_error;
    std::unique_ptr<SqliteStore> m_db;
    std::unique_ptr<SqliteHub> m_hub;
    std::unique_ptr<HubService> m_service;
    std::unique_ptr<FleetReports> m_reports;
};
