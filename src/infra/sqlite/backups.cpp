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
#include <cstdlib>
#include <filesystem>
#include <optional>

namespace {
constexpr int ProcessTimeoutMs = 10 * 60 * 1000;
constexpr int BusyTimeoutMs = 5000;
// More rows or files than a database of allot's has tables or a folder has backups.
constexpr int MaxRows = 10'000;
constexpr int MaxFolderEntries = 10'000;
constexpr int MaxNameTries = 100;

Outcome failure(const QString &message) { return Outcome::failure(toStd(message)); }

// allot-20261207-031500.db, allot-20261207-031500-pre-v3.db.zst, allot-20261207-031500-pre-restore.db
// A local time that happens twice (the hour a clock is turned back) carries its offset from UTC, so
// the name says which of the two it is; every other name is the plain local time.
QString nameOf(BackupKind kind, int version, std::int64_t at, const QTimeZone &zone, bool compressed) {
    const QDateTime local = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(at), zone);
    QString name = "allot-" + local.toString("yyyyMMdd-HHmmss");
    if (QDateTime(local.date(), local.time(), zone).toMSecsSinceEpoch() != at) {
        const int minutes = std::abs(local.offsetFromUtc()) / 60;
        name += QString(local.offsetFromUtc() < 0 ? "-" : "+")
                + QString("%1%2").arg(minutes / 60, 2, 10, QLatin1Char('0')).arg(minutes % 60, 2, 10, QLatin1Char('0'));
    }
    if (kind == BackupKind::PreMigration)
        name += "-pre-v" + QString::number(version);
    else if (kind == BackupKind::PreRestore)
        name += "-pre-restore";
    return name + (compressed ? ".db.zst" : ".db");
}

std::optional<BackupEntry> entryOf(const QFileInfo &file, const QTimeZone &zone) {
    static const QRegularExpression pattern(
        R"(^allot-(\d{8}-\d{6})([+-]\d{4})?(?:-pre-v(\d+)|(-pre-restore))?\.db(\.zst)?$)");
    const QRegularExpressionMatch match = pattern.match(file.fileName());
    if (!match.hasMatch())
        return std::nullopt;
    // The digits are the local time the copy was named for, read in the zone asked for.
    const QString stamp = match.captured(1);
    const QDate day = QDate::fromString(stamp.left(8), "yyyyMMdd");
    const QTime time = QTime::fromString(stamp.right(6), "HHmmss");
    if (!day.isValid() || !time.isValid())
        return std::nullopt;
    // A name with an offset says which of two repeated local times it is.
    const QString offset = match.captured(2);
    const QTimeZone named =
        offset.isEmpty()
            ? zone
            : QTimeZone::fromSecondsAheadOfUtc((offset.at(0) == '-' ? -1 : 1)
                                               * ((offset.mid(1, 2).toInt() * 3600) + (offset.mid(3, 2).toInt() * 60)));
    const QDateTime inZone(day, time, named);
    if (!inZone.isValid())
        return std::nullopt;
    BackupEntry entry;
    entry.name = toStd(file.fileName());
    entry.path = toStd(file.absoluteFilePath());
    entry.at = inZone.toMSecsSinceEpoch();
    entry.size = file.size();
    entry.compressed = !match.captured(5).isEmpty();
    if (!match.captured(3).isEmpty()) {
        entry.kind = BackupKind::PreMigration;
        entry.version = match.captured(3).toInt();
    } else if (!match.captured(4).isEmpty()) {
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

// Whether SQLite can read a file as a database and finds it whole.
bool isReadable(const QString &file) {
    const std::optional<QStringList> checked = column(file, "PRAGMA quick_check");
    return checked && checked->value(0) == "ok";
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
    if (!isReadable(file))
        return failure("it isn't a whole SQLite database");
    const std::optional<QStringList> tables = column(file, TablesSql);
    if (!tables || !tables->contains("messages"))
        return failure("it isn't an allot database");
    return hasItsTables(file, scratchParent);
}

// Folds the write-ahead log into the database file and empties it, so what is about to be replaced
// is whole in one file. A file SQLite can't read has no log worth keeping and passes; a readable
// database whose log couldn't be emptied (a reader holds it) stops the restore, since removing the
// log would drop commits the file doesn't hold yet.
Outcome checkpoint(const QString &file) {
    const QString name = "allot-checkpoint-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    Outcome result;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(file);
        db.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=%1").arg(BusyTimeoutMs));
        if (db.open()) {
            QSqlQuery q(db);
            const bool ran = q.exec("PRAGMA wal_checkpoint(TRUNCATE)");
            const bool busy = ran && q.next() && q.value(0).toInt() != 0;
            q.finish();
            if (busy)
                result = failure("The database is in use and its log can't be folded in; stop what is using it");
            else if (!ran && isReadable(file))
                result = failure("Can't fold the database's log into it: " + q.lastError().text());
        }
        db.close();
    }
    QSqlDatabase::removeDatabase(name);
    return result;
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
    // Only for a file SQLite can't read and that has no log of commits beside it: for a database that
    // is whole, the main file alone could leave out what only its log holds.
    if (!copied.ok() && kind == BackupKind::PreRestore && !isReadable(m_database)
        && QFileInfo(m_database + "-wal").size() == 0) {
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
    const Outcome made = staged.compress ? zstd({"-q", "-f", "-o", staged.packed, staged.plain}) : Outcome{};
    if (!made.ok())
        return {made, {}, {}};
    const QString ready = staged.compress ? staged.packed : staged.plain;
    // A copy is a snapshot of its moment and never stands in for another: a name that is taken (another
    // copy in the same second) gives way to the next second's, and the rename never replaces a file.
    for (int tries = 0; tries < MaxNameTries; ++tries, at += 1000) {
        const QString finalPath = m_folder + "/" + nameOf(kind, version, at, m_zone, staged.compress);
        if (QFile::rename(ready, finalPath)) {
            const std::optional<BackupEntry> entry = entryOf(QFileInfo(finalPath), m_zone);
            return entry ? BackupMade{{}, *entry, {}} : BackupMade{failure("Can't read back " + finalPath), {}, {}};
        }
        // The rename refuses a name another process took meanwhile; any other reason ends the try.
        if (!QFileInfo::exists(finalPath))
            return {failure("Can't rename " + ready + " to " + finalPath), {}, {}};
    }
    return {failure("No free name for a copy in " + m_folder), {}, {}};
}

std::vector<BackupEntry> SqliteBackups::list() const {
    std::vector<BackupEntry> entries;
    // The folder is read one name at a time and only up to a bound: files that aren't copies are
    // never pruned, so they must not decide how much work a listing is.
    // Everything is counted, hidden files and folders too: the iterator skips what its filter excludes
    // without counting it, and a folder of such names would be walked whole.
    QDirIterator names(m_folder, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (int seen = 0; seen < MaxFolderEntries && names.hasNext(); ++seen) {
        const QFileInfo info(names.next());
        if (!info.isFile())
            continue;
        if (const std::optional<BackupEntry> entry = entryOf(info, m_zone))
            entries.push_back(*entry);
    }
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
    else
        made = vacuumInto(source.absoluteFilePath(), staged);  // SQLite's own copy, log included
    // Whatever the source's permissions were, the live database has to be writable by its owner.
    if (made.ok() && !QFile::setPermissions(staged, QFileDevice::ReadOwner | QFileDevice::WriteOwner))
        made = failure("Can't make " + staged + " writable");
    if (made.ok())
        made = verifyDatabase(staged, stateDir);
    if (!made.ok())
        return Outcome::failure("Can't restore " + toStd(source.fileName()) + ": " + made.error);
    // What the database holds goes into its own file before the log is dropped, so a restore that is
    // interrupted between the two steps leaves the old database whole.
    if (databaseExists())
        if (const Outcome folded = checkpoint(m_database); !folded.ok())
            return folded;
    if (const Outcome removed = removeSidecars(m_database); !removed.ok())
        return removed;
    return renameOver(staged, m_database);
}
