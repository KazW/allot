#pragma once

#include "domain/backup_store.h"

#include <QString>
#include <QTimeZone>
#include <cstdint>

// The backup folder next to allot's database: SQLite makes the copies, zstd
// compresses them when it is on PATH. A copy is written under a temporary name
// and renamed when whole, so a half-written one never looks complete.
//
// The copy is `VACUUM INTO`, SQLite's own: one read transaction on the live
// database, so the daemon, the hook and the window keep writing meanwhile (WAL
// readers don't block writers) and the copy is a consistent snapshot of one
// moment. It goes page by page into the file, never into memory, and needs
// nothing of Qt's driver beyond SQL. The backup API would need the raw
// sqlite3 handle, which Qt only hands out as an opaque pointer.
class SqliteBackups : public BackupStore {
  public:
    SqliteBackups(QString database, QString folder, QTimeZone zone = QTimeZone::systemTimeZone())
        : m_database(std::move(database)), m_folder(std::move(folder)), m_zone(std::move(zone)) {}

    [[nodiscard]] const QString &folder() const { return m_folder; }
    [[nodiscard]] bool databaseExists() const override;
    [[nodiscard]] BackupMade create(BackupKind kind, int version, std::int64_t at) override;
    [[nodiscard]] std::vector<BackupEntry> list() const override;
    [[nodiscard]] Outcome remove(const BackupEntry &entry) override;
    [[nodiscard]] Outcome restore(const std::string &file) override;

  private:
    // A copy made but not yet in the folder.
    struct Staged {
        QString plain;   // the database as SQLite wrote it
        QString packed;  // the same compressed, when it will be
        bool compress = false;
    };
    [[nodiscard]] BackupMade publish(BackupKind kind, int version, std::int64_t at, const Staged &staged);

    QString m_database;
    QString m_folder;
    QTimeZone m_zone;
};
