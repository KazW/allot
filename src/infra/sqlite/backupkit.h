#pragma once

#include "app/backupservice.h"
#include "infra/sqlite/backups.h"
#include "infra/system/calendar.h"
#include "infra/system/clock.h"
#include "infra/system/daemonprobe.h"

#include <QString>

// The backup service on its adapters, for the three places that need it: the
// daemon's schedule, the backup commands, and the store's copy before a
// migration (which can't wait for a Runtime, since opening one is what
// migrates).
class BackupKit {
  public:
    // allot's own database and backup folder.
    BackupKit();
    // A database elsewhere, with its backups in a folder beside it.
    explicit BackupKit(const QString &database);
    BackupKit(const BackupKit &) = delete;
    BackupKit &operator=(const BackupKit &) = delete;
    BackupKit(BackupKit &&) = delete;
    BackupKit &operator=(BackupKit &&) = delete;
    ~BackupKit() = default;

    BackupService &service() { return m_service; }
    [[nodiscard]] const SqliteBackups &store() const { return m_store; }

  private:
    SqliteBackups m_store;
    SystemClock m_clock;
    SystemCalendar m_calendar;
    SystemdDaemonProbe m_daemon;
    BackupService m_service;
};

// What a failed backup service call says to a person: the core only names the problem.
QString backupProblemText(const BackupResult &result);
