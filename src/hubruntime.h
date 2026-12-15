#pragma once

#include "app/hubservice.h"
#include "infra/sqlite/hubstore.h"
#include "infra/sqlite/store.h"
#include "infra/system/clock.h"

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
    [[nodiscard]] const SystemClock &clock() const { return m_clock; }

  private:
    SystemClock m_clock;
    QString m_error;
    std::unique_ptr<SqliteStore> m_db;
    std::unique_ptr<SqliteHub> m_hub;
    std::unique_ptr<HubService> m_service;
};
