#pragma once

#include "domain/outcome.h"

#include <cstdint>
#include <string>
#include <vector>

// Why a copy of the database was taken, which decides how many are kept.
enum class BackupKind : std::uint8_t {
    Daily,         // the daemon's once a day
    PreMigration,  // before a schema migration; the entry's version is the schema the copy holds
    PreRestore,    // the database `allot restore` replaced
};

// One copy of the database in the backup folder.
struct BackupEntry {
    std::string name;  // the file's name, which carries the kind, version and moment
    std::string path;  // where it is
    BackupKind kind = BackupKind::Daily;
    int version = 0;        // PreMigration only: the schema version the copy holds
    std::int64_t at = 0;    // when it was taken, ms since epoch
    std::int64_t size = 0;  // bytes on disk
    bool compressed = false;
};

// Why the backup service refused or failed, for the edge to put in words (the
// core builds no messages for a person). `detail` is the adapter's own reason.
enum class BackupProblem : std::uint8_t {
    None,
    BackupFailed,           // the daily copy couldn't be made
    PruneFailed,            // the copy was made but an old one couldn't be deleted
    MigrationBackupFailed,  // the copy before a migration couldn't be made: the migration must not run
    DaemonRunning,          // a restore was asked for while the daemon runs
    KeepFailed,             // the current database couldn't be kept first, so a restore didn't go on
    RestoreFailed,          // the adapter couldn't put the copy in place
};

struct [[nodiscard]] BackupResult {
    BackupProblem problem = BackupProblem::None;
    std::string detail;
    [[nodiscard]] bool ok() const { return problem == BackupProblem::None; }
};

// What making a copy gave: the entry, or why not.
struct [[nodiscard]] BackupMade {
    Outcome outcome;
    BackupEntry entry;
    Outcome pruneOutcome;  // the copy was made even if the old ones couldn't all be deleted
};

// Where copies of the database are kept. The adapter makes a consistent copy
// of the live database while the daemon and the hooks go on writing to it,
// and never holds the whole database in memory.
class BackupStore {
  public:
    BackupStore() = default;
    BackupStore(const BackupStore &) = delete;
    BackupStore &operator=(const BackupStore &) = delete;
    BackupStore(BackupStore &&) = delete;
    BackupStore &operator=(BackupStore &&) = delete;
    virtual ~BackupStore() = default;
    // Whether there is a live database to copy: a new install has none yet.
    [[nodiscard]] virtual bool databaseExists() const = 0;
    // Copies the live database. A half-written copy is never listed.
    [[nodiscard]] virtual BackupMade create(BackupKind kind, int version, std::int64_t at) = 0;
    // The copies there are, newest first.
    [[nodiscard]] virtual std::vector<BackupEntry> list() const = 0;
    [[nodiscard]] virtual Outcome remove(const BackupEntry &entry) = 0;
    // Puts a copy (a path, or the name of one in the folder) in place of the live database.
    [[nodiscard]] virtual Outcome restore(const std::string &file) = 0;
};
