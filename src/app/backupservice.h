#pragma once

#include "domain/backup_store.h"
#include "domain/calendar.h"
#include "domain/clock.h"
#include "domain/daemon_probe.h"
#include "domain/outcome.h"

#include <cstdint>
#include <string>
#include <vector>

// The database is the only copy of the plan's readings, so allot keeps copies
// of it: one a day, one before each schema migration, and one of what a
// restore replaces. Only the newest of each are kept, and old ones are
// deleted only once a new copy has succeeded.
class BackupService {
  public:
    // The ports the service works through.
    struct Ports {
        BackupStore &store;
        const Clock &clock;
        const Calendar &calendar;
        const DaemonProbe &daemon;
    };

    static constexpr int DailyKept = 7;
    static constexpr int PreMigrationKept = 3;
    static constexpr int PreRestoreKept = 3;

    explicit BackupService(const Ports &ports)
        : m_store(ports.store), m_clock(ports.clock), m_calendar(ports.calendar), m_daemon(ports.daemon) {}

    // A copy now, then the old copies past their limits are deleted.
    // `keep` names a copy that must survive the pruning (the one a restore is about to read).
    [[nodiscard]] BackupMade backUp(BackupKind kind, int version = 0, const std::string &keep = {});
    // The daemon's schedule: a copy at its first tick of a new local day, and at
    // its first tick when the newest copy is more than 24 hours old. A failed
    // copy is tried again after ten minutes. Call it on every tick.
    [[nodiscard]] BackupResult tick();
    // The copy that has to come before a migration of a database at `version`.
    // The migration must not run when this fails; the error says why.
    [[nodiscard]] BackupResult beforeMigration(int version);
    // Replaces the database with a copy, once a copy of the current one is
    // kept. Refused while the daemon runs.
    [[nodiscard]] BackupResult restore(const std::string &file);
    // The copies, newest first.
    [[nodiscard]] std::vector<BackupEntry> list() const;

  private:
    [[nodiscard]] bool staleAtStartup(std::int64_t now) const;
    [[nodiscard]] Outcome prune(const std::string &fresh, const std::string &keep);

    BackupStore &m_store;
    const Clock &m_clock;
    const Calendar &m_calendar;
    const DaemonProbe &m_daemon;
    bool m_started = false;  // the schedule has seen its first tick through
    std::int64_t m_day = 0;  // the local day of the last copy or the first tick
    std::int64_t m_retryAt = 0;
};
