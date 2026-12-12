#include "infra/sqlite/backups.h"

#include "infra/sqlite/store.h"
#include "qtstd.h"

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTime>
#include <QUuid>
#include <algorithm>
#include <filesystem>
#include <optional>

namespace {
constexpr int ProcessTimeoutMs = 10 * 60 * 1000;
constexpr int BusyTimeoutMs = 5000;
// More rows or files than a database of allot's has tables or a folder has backups.
constexpr int MaxRows = 10'000;
constexpr int MaxFolderEntries = 10'000;

Outcome failure(const QString &message) { return Outcome::failure(toStd(message)); }

// allot-20261207-031500.db, allot-20261207-031500-pre-v3.db.zst, allot-20261207-031500-pre-restore.db
QString nameOf(BackupKind kind, int version, std::int64_t at, const QTimeZone &zone, bool compressed) {
    QString name = "allot-" + QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(at), zone).toString("yyyyMMdd-HHmmss");
    if (kind == BackupKind::PreMigration)
        name += "-pre-v" + QString::number(version);
    else if (kind == BackupKind::PreRestore)
        name += "-pre-restore";
    return name + (compressed ? ".db.zst" : ".db");
}

std::optional<BackupEntry> entryOf(const QFileInfo &file, const QTimeZone &zone) {
    static const QRegularExpression pattern(R"(^allot-(\d{8}-\d{6})(?:-pre-v(\d+)|(-pre-restore))?\.db(\.zst)?$)");
    const QRegularExpressionMatch match = pattern.match(file.fileName());
    if (!match.hasMatch())
        return std::nullopt;
    // The digits are the local time the copy was named for, read in the zone asked for.
    const QString stamp = match.captured(1);
    const QDateTime inZone(QDate::fromString(stamp.left(8), "yyyyMMdd"), QTime::fromString(stamp.right(6), "HHmmss"),
                           zone);
    if (!inZone.isValid())
        return std::nullopt;
    BackupEntry entry;
    entry.name = toStd(file.fileName());
    entry.path = toStd(file.absoluteFilePath());
    entry.at = inZone.toMSecsSinceEpoch();
    entry.size = file.size();
    entry.compressed = !match.captured(4).isEmpty();
    if (!match.captured(2).isEmpty()) {
        entry.kind = BackupKind::PreMigration;
        entry.version = match.captured(2).toInt();
    } else if (!match.captured(3).isEmpty()) {
        entry.kind = BackupKind::PreRestore;
    }
    return entry;
}

// One read transaction on the database, written out page by page to `target`
// (which must not exist). The connection is read-only, so a backup can never
// create or change the database it copies.
Outcome vacuumInto(const QString &database, const QString &target) {
    const QString name = "allot-backup-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    Outcome result;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(database);
        db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=%1").arg(BusyTimeoutMs));
        if (!db.open()) {
            result = failure(db.lastError().text());
        } else {
            QSqlQuery q(db);
            bool ran = q.prepare("VACUUM INTO ?");
            if (ran) {
                q.addBindValue(target);
                ran = q.exec();
            }
            if (!ran)
                result = failure(q.lastError().text());
            q.finish();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(name);
    return result;
}

// Runs zstd (found on PATH) and reports what it said when it fails.
Outcome zstd(const QStringList &arguments) {
    const QString program = QStandardPaths::findExecutable("zstd");
    if (program.isEmpty())
        return failure("zstd isn't installed");
    QProcess process;
    process.start(program, arguments);
    if (!process.waitForStarted(ProcessTimeoutMs))
        return failure("Can't run zstd");
    if (!process.waitForFinished(ProcessTimeoutMs)) {
        process.kill();
        static_cast<void>(process.waitForFinished(ProcessTimeoutMs));
        return failure("zstd took too long");
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return failure("zstd failed: " + QString::fromUtf8(process.readAllStandardError()).trimmed());
    return {};
}

// A rename that replaces what is there, atomically (QFile::rename refuses to).
Outcome renameOver(const QString &from, const QString &to) {
    std::error_code error;
    std::filesystem::rename(toStd(from).c_str(), toStd(to).c_str(), error);
    return error ? failure("Can't rename " + from + ": " + toQt(error.message())) : Outcome{};
}

// The first column of a query's rows. A file that isn't ours may hold any
// number of tables: past the bound it is not one of ours, and nothing is read.
std::optional<QStringList> readRows(QSqlQuery &q) {
    QStringList rows;
    for (int count = 0; q.next(); ++count) {
        if (count >= MaxRows)
            return std::nullopt;
        rows.append(q.value(0).toString());
    }
    return rows;
}

// One column of a query's rows, from a database file opened read-only on a
// connection of its own; nullopt when it can't be opened or the query fails.
std::optional<QStringList> column(const QString &file, const QString &sql) {
    const QString name = "allot-read-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    std::optional<QStringList> rows;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(file);
        db.setConnectOptions("QSQLITE_OPEN_READONLY");
        if (db.open()) {
            QSqlQuery q(db);
            if (q.exec(sql))
                rows = readRows(q);
            q.finish();
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(name);
    return rows;
}

constexpr auto TablesSql = "SELECT name FROM sqlite_master WHERE type = 'table' ORDER BY name";

// The schema version a database file holds.
std::optional<int> versionOf(const QString &file) {
    const std::optional<QStringList> rows = column(file, "PRAGMA user_version");
    return rows && !rows->isEmpty() ? std::optional<int>(rows->first().toInt()) : std::nullopt;
}

// A copy at the current schema has every table a database of this build makes
// (found by making one). An older copy has fewer and is upgraded when it is opened.
Outcome hasItsTables(const QString &file, const QString &scratchParent) {
    const QTemporaryDir scratch(scratchParent + "/restore-check-XXXXXX");
    if (!scratch.isValid())
        return failure("Can't make a folder in " + scratchParent);
    const QString fresh = scratch.filePath("fresh.db");
    {
        const SqliteStore store(fresh);
        if (!store.ok())
            return failure(store.error());
    }
    const std::optional<int> current = versionOf(fresh);
    const std::optional<int> held = versionOf(file);
    if (!current || !held || *held < *current)
        return {};
    const QStringList wanted = column(fresh, TablesSql).value_or(QStringList());
    const QStringList have = column(file, TablesSql).value_or(QStringList());
    const auto missing =
        std::find_if(wanted.cbegin(), wanted.cend(), [&have](const QString &table) { return !have.contains(table); });
    return missing == wanted.cend() ? Outcome{} : failure("it lacks the table " + *missing);
}

// Whether a file is a whole allot database: SQLite says it is intact, it has
// allot's tables, and none is missing from one at the current schema.
Outcome verifyDatabase(const QString &file, const QString &scratchParent) {
    const std::optional<QStringList> checked = column(file, "PRAGMA quick_check");
    if (!checked || checked->value(0) != "ok")
        return failure("it isn't a whole SQLite database");
    const std::optional<QStringList> tables = column(file, TablesSql);
    if (!tables || !tables->contains("messages"))
        return failure("it isn't an allot database");
    return hasItsTables(file, scratchParent);
}

// Folds the write-ahead log into the database file and empties it, so what is
// about to be replaced is whole in one file. Best effort: nothing needs it to work.
void checkpoint(const QString &file) {
    const QString name = "allot-checkpoint-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(file);
        db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=%1").arg(BusyTimeoutMs));
        if (db.open()) {
            QSqlQuery q(db);
            static_cast<void>(q.exec("PRAGMA wal_checkpoint(TRUNCATE)"));
            q.finish();
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(name);
}

// The sidecars of the database being replaced must go: a log that outlived its database would be
// replayed onto the new one. One that can't be removed stops the restore.
Outcome removeSidecars(const QString &database) {
    for (const char *suffix : {"-wal", "-shm"}) {
        const QString file = database + suffix;
        if (QFileInfo::exists(file) && !QFile::remove(file))
            return failure("Can't remove " + file);
    }
    return {};
}
}  // namespace

bool SqliteBackups::databaseExists() const { return QFileInfo::exists(m_database); }

BackupMade SqliteBackups::create(BackupKind kind, int version, std::int64_t at) {
    if (!databaseExists())
        return {failure("There is no database at " + m_database), {}, {}};
    if (!QDir().mkpath(m_folder))
        return {failure("Can't create " + m_folder), {}, {}};
    static_cast<void>(
        QFile::setPermissions(m_folder, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    // Temporary files no other call can share, and hidden: the listing never shows one, and
    // this call removes only its own.
    const QString token = QUuid::createUuid().toString(QUuid::Id128);
    const Staged staged{m_folder + "/." + token + ".plain.tmp", m_folder + "/." + token + ".packed.tmp",
                        !QStandardPaths::findExecutable("zstd").isEmpty()};
    const auto cleanup = qScopeGuard([&] {
        static_cast<void>(QFile::remove(staged.plain));
        static_cast<void>(QFile::remove(staged.packed));
    });
    Outcome copied = vacuumInto(m_database, staged.plain);
    // A restore replaces what is there even if SQLite can't read it: its bytes are kept as they are,
    // so the damaged file stays recoverable.
    if (!copied.ok() && kind == BackupKind::PreRestore) {
        static_cast<void>(QFile::remove(staged.plain));
        if (QFile::copy(m_database, staged.plain))
            copied = {};
    }
    if (!copied.ok())
        return {copied, {}, {}};
    // A copy before a migration is named for the schema it holds, which may be newer than what the
    // caller read if another process migrated in between.
    const int held = kind == BackupKind::PreMigration ? versionOf(staged.plain).value_or(version) : 0;
    return publish(kind, held, at, staged);
}

// Names the staged copy for what it is and renames it into the folder, which is the one step that
// makes it appear.
BackupMade SqliteBackups::publish(BackupKind kind, int version, std::int64_t at, const Staged &staged) {
    QString name = nameOf(kind, version, at, m_zone, staged.compress);
    // A restore's copy is the database as it was then, never an earlier copy of the same
    // second: the next second gives it a name of its own.
    for (int tries = 0; kind == BackupKind::PreRestore && QFileInfo::exists(m_folder + "/" + name) && tries < 100;
         ++tries) {
        at += 1000;
        name = nameOf(kind, version, at, m_zone, staged.compress);
    }
    const QString finalPath = m_folder + "/" + name;
    if (kind == BackupKind::PreRestore && QFileInfo::exists(finalPath))
        return {failure("A copy named " + name + " already exists"), {}, {}};
    // Another process that took the same copy in the same second left the same file.
    if (!QFileInfo::exists(finalPath)) {
        Outcome made = staged.compress ? zstd({"-q", "-f", "-o", staged.packed, staged.plain}) : Outcome{};
        if (made.ok())
            made = renameOver(staged.compress ? staged.packed : staged.plain, finalPath);
        if (!made.ok())
            return {made, {}, {}};
    }
    const std::optional<BackupEntry> entry = entryOf(QFileInfo(finalPath), m_zone);
    if (!entry)
        return {failure("Can't read back " + finalPath), {}, {}};
    return {{}, *entry, {}};
}

std::vector<BackupEntry> SqliteBackups::list() const {
    std::vector<BackupEntry> entries;
    // The folder is read one name at a time and only up to a bound: files that aren't copies are
    // never pruned, so they must not decide how much work a listing is.
    QDirIterator names(m_folder, QDir::Files | QDir::NoDotAndDotDot);
    for (int seen = 0; seen < MaxFolderEntries && names.hasNext(); ++seen)
        if (const std::optional<BackupEntry> entry = entryOf(QFileInfo(names.next()), m_zone))
            entries.push_back(*entry);
    std::sort(entries.begin(), entries.end(),
              [](const BackupEntry &a, const BackupEntry &b) { return a.at != b.at ? a.at > b.at : a.name > b.name; });
    return entries;
}

Outcome SqliteBackups::remove(const BackupEntry &entry) {
    return QFile::remove(toQt(entry.path)) ? Outcome{} : failure("Can't delete " + toQt(entry.path));
}

// The copy is made whole beside the database (the same file system, so the
// last step is one atomic rename) and checked before anything is replaced.
Outcome SqliteBackups::restore(const std::string &file) {
    QFileInfo source(toQt(file));
    if (!source.exists() && !toQt(file).contains('/'))
        source = QFileInfo(m_folder + "/" + toQt(file));
    if (!source.isFile())
        return failure("No such backup: " + toQt(file));
    const QString stateDir = QFileInfo(m_database).absolutePath();
    if (!QDir().mkpath(stateDir))
        return failure("Can't create " + stateDir);
    // A path of this run's own: another restore can't rewrite what this one has checked.
    const QString staged = m_database + ".restoring-" + QUuid::createUuid().toString(QUuid::Id128);
    const auto cleanup = qScopeGuard([&] { static_cast<void>(QFile::remove(staged)); });
    Outcome made;
    if (source.fileName().endsWith(".zst"))
        made = zstd({"-d", "-q", "-f", "-o", staged, source.absoluteFilePath()});
    else if (!QFile::copy(source.absoluteFilePath(), staged))
        made = failure("Can't copy " + source.absoluteFilePath());
    if (made.ok())
        made = verifyDatabase(staged, stateDir);
    if (!made.ok())
        return Outcome::failure("Can't restore " + toStd(source.fileName()) + ": " + made.error);
    // What the database holds goes into its own file before the log is dropped, so a restore that is
    // interrupted between the two steps leaves the old database whole.
    if (databaseExists())
        checkpoint(m_database);
    if (const Outcome removed = removeSidecars(m_database); !removed.ok())
        return removed;
    return renameOver(staged, m_database);
}
