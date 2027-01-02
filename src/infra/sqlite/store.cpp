#include "infra/sqlite/store.h"

#include "infra/paths.h"
#include "qtstd.h"
#include "qtjson.h"

#include <QDir>
#include <QFileInfo>
#include <QSqlError>
#include <QJsonDocument>
#include <QScopeGuard>
#include <cmath>
#include <QSqlQuery>
#include <QUuid>
#include <algorithm>
#include <array>
#include <cstdint>

namespace {
// A statement that can't be prepared or run leaves its query inactive: the
// exec() after a prepare() reports it where its result is read, and next()
// finds no row where it isn't. A ROLLBACK after a failure has nothing left to
// try. These are the calls that knowingly drop the result.
void prepare(QSqlQuery &query, const QString &sql) { static_cast<void>(query.prepare(sql)); }
void run(QSqlQuery &query) { static_cast<void>(query.exec()); }
void run(QSqlQuery &query, const QString &sql) { static_cast<void>(query.exec(sql)); }

// An optional text column: nullopt is NULL, and present text (empty included)
// is bound as it is.
QVariant optionalText(const std::optional<std::string> &text) { return text ? QVariant(toQt(*text)) : QVariant(); }

std::optional<std::string> readOptionalText(const QVariant &value) {
    return value.isNull() ? std::nullopt : std::optional<std::string>(toStd(value.toString()));
}

// std::int64_t is `long` here and Qt's own 64-bit type is `long long`, so a
// bare value binds ambiguously.
QVariant sqlInt(std::int64_t value) { return {static_cast<qlonglong>(value)}; }
}

SqliteStore::SqliteStore(const QString &path) : m_name("allot-" + QUuid::createUuid().toString(QUuid::WithoutBraces)) {
    const QString file = path.isEmpty() ? Paths::database() : path;
    if (!QDir().mkpath(QFileInfo(file).absolutePath())) {
        m_error = QStringLiteral("Can't create %1").arg(QFileInfo(file).absolutePath());
        return;
    }
    m_db = QSqlDatabase::addDatabase("QSQLITE", m_name);
    m_db.setDatabaseName(file);
    m_db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=5000");
    if (!m_db.open()) {
        m_error = m_db.lastError().text();
        return;
    }
    migrate();
}

SqliteStore::~SqliteStore() {
    m_db.close();
    m_db = QSqlDatabase();
    if (!m_name.isEmpty() && QSqlDatabase::contains(m_name))
        QSqlDatabase::removeDatabase(m_name);
}

namespace {

// The shares reports gave the projects, by window. Plain tables that nothing
// older reads, so they need no version of their own.
constexpr std::array kShareTables{
    "CREATE TABLE IF NOT EXISTS share_windows(provider TEXT NOT NULL, account TEXT NOT NULL, window TEXT NOT NULL,"
    " start INTEGER NOT NULL, PRIMARY KEY(provider, account, window))",
    "CREATE TABLE IF NOT EXISTS shares(provider TEXT NOT NULL, account TEXT NOT NULL, window TEXT NOT NULL,"
    " project TEXT NOT NULL, percent REAL NOT NULL, PRIMARY KEY(provider, account, window, project))",
    "CREATE TABLE IF NOT EXISTS share_units(provider TEXT NOT NULL, account TEXT NOT NULL, window TEXT NOT NULL,"
    " project TEXT NOT NULL, family TEXT NOT NULL, units REAL NOT NULL,"
    " PRIMARY KEY(provider, account, window, project, family))",
};

// files: how far each transcript has been read, so a scan only reads what was
// appended since. projects: transcript folder -> project path. messages: one
// row per API response (Claude Code writes a response several times while it
// streams; the id keeps one). readings: the plan's official utilization over
// time, which the calibration fits against.
constexpr std::array kSchema{
    "CREATE TABLE IF NOT EXISTS files(path TEXT PRIMARY KEY, size INTEGER, offset INTEGER)",
    "CREATE TABLE IF NOT EXISTS projects(key TEXT PRIMARY KEY, path TEXT NOT NULL)",
    "CREATE TABLE IF NOT EXISTS messages(id TEXT PRIMARY KEY, ts INTEGER NOT NULL, project TEXT NOT NULL,"
    " session TEXT, model TEXT, family TEXT, input INTEGER, output INTEGER, cw5m INTEGER, cw1h INTEGER, cr INTEGER)",
    "CREATE INDEX IF NOT EXISTS messages_ts ON messages(ts)",
    "CREATE INDEX IF NOT EXISTS messages_project_ts ON messages(project, ts)",
    "CREATE TABLE IF NOT EXISTS readings(ts INTEGER NOT NULL, source TEXT NOT NULL, window TEXT NOT NULL,"
    " percent REAL NOT NULL, resets_at INTEGER, PRIMARY KEY(ts, source, window))",
    "CREATE INDEX IF NOT EXISTS readings_window_ts ON readings(window, ts)",
    "CREATE TABLE IF NOT EXISTS notified(project TEXT, window TEXT, resets_at INTEGER, level INTEGER,"
    " PRIMARY KEY(project, window, resets_at, level))",
    "CREATE TABLE IF NOT EXISTS meta(key TEXT PRIMARY KEY, value TEXT)",
};

// Version 2: readings know their session and account (the switcher runs two
// accounts over the same transcripts), and session_accounts records which
// account each session ran as, from when.
constexpr std::array kAccounts{
    "ALTER TABLE readings ADD COLUMN session TEXT",
    "ALTER TABLE readings ADD COLUMN account TEXT",
    "CREATE TABLE IF NOT EXISTS session_accounts(session TEXT NOT NULL, account TEXT NOT NULL, since INTEGER NOT NULL, PRIMARY KEY(session, account))",
    // Version 1 readings couldn't tell accounts or stale sessions apart.
    "DELETE FROM readings",
    "DELETE FROM meta WHERE key LIKE 'fit.%'",
    // Read every transcript again for the "you've hit your limit" lines.
    "DELETE FROM files",
    "PRAGMA user_version=2",
};

// Version 3: usage, readings, sessions, alerts and the scan bookkeeping belong
// to a provider. Everything recorded before was Claude Code's, so the column's
// default (and the copies below) name it. The tables whose primary key has to
// gain the provider (messages, readings, session accounts, alerts, projects)
// are rebuilt, the same way for a fresh database as for an old one, since both
// pass through here; the fits cached in meta are dropped, since they were
// keyed without it and refit within minutes. All or nothing: a half-migrated
// database would be unreadable.
constexpr std::array kProviders{
    "CREATE TABLE messages_v3(provider TEXT NOT NULL, id TEXT NOT NULL, ts INTEGER NOT NULL,"
    " project TEXT NOT NULL, session TEXT, model TEXT, family TEXT, input INTEGER, output INTEGER,"
    " cw5m INTEGER, cw1h INTEGER, cr INTEGER, PRIMARY KEY(provider, id))",
    "INSERT INTO messages_v3 SELECT 'claude', id, ts, project, session, model, family, input, output,"
    " cw5m, cw1h, cr FROM messages",
    "DROP TABLE messages",
    "ALTER TABLE messages_v3 RENAME TO messages",
    "CREATE INDEX messages_provider_ts ON messages(provider, ts)",
    "CREATE INDEX messages_project_ts ON messages(project, ts)",
    "ALTER TABLE files ADD COLUMN provider TEXT NOT NULL DEFAULT 'claude'",
    "CREATE TABLE session_accounts_v3(provider TEXT NOT NULL, session TEXT NOT NULL, account TEXT NOT NULL,"
    " since INTEGER NOT NULL, PRIMARY KEY(provider, session, account))",
    "INSERT INTO session_accounts_v3 SELECT 'claude', session, account, since FROM session_accounts",
    "DROP TABLE session_accounts",
    "ALTER TABLE session_accounts_v3 RENAME TO session_accounts",
    "CREATE TABLE readings_v3(provider TEXT NOT NULL, ts INTEGER NOT NULL, source TEXT NOT NULL,"
    " window TEXT NOT NULL, percent REAL NOT NULL, resets_at INTEGER, session TEXT, account TEXT,"
    " PRIMARY KEY(provider, ts, source, window))",
    "INSERT INTO readings_v3 SELECT 'claude', ts, source, window, percent, resets_at, session, account"
    " FROM readings",
    "DROP TABLE readings",
    "ALTER TABLE readings_v3 RENAME TO readings",
    "CREATE INDEX readings_window_ts ON readings(provider, window, ts)",
    "CREATE TABLE notified_v3(provider TEXT NOT NULL, project TEXT, window TEXT, resets_at INTEGER, level INTEGER,"
    " PRIMARY KEY(provider, project, window, resets_at, level))",
    "INSERT INTO notified_v3 SELECT 'claude', project, window, resets_at, level FROM notified",
    "DROP TABLE notified",
    "ALTER TABLE notified_v3 RENAME TO notified",
    "CREATE TABLE projects_v3(provider TEXT NOT NULL, key TEXT NOT NULL, path TEXT NOT NULL,"
    " PRIMARY KEY(provider, key))",
    "INSERT INTO projects_v3 SELECT 'claude', key, path FROM projects",
    "DROP TABLE projects",
    "ALTER TABLE projects_v3 RENAME TO projects",
    "DELETE FROM meta WHERE key LIKE 'fit.%'",
    "PRAGMA user_version=3",
};

// Versions 4, 5, 6 and 7 are one correction each, with the same cure: the fits
// cached from before, and the shares worked out from them, are dropped, and
// every share generation moves on so that a running daemon drops what it
// holds too, so the correction shows at once. The readings themselves are
// kept: the calibration decides which to trust.
// Version 4: a status line that woke after hours idle used to be dated by its
// session's last response, putting the plan's level of now hours into the
// past, and the calibration set such readings aside.
// Version 5: one wrong high reading early in a window hid every real reading
// below it, and the calibration now keeps only readings that never fall.
// Version 6: stale status lines outvoted the plan's own record, which now
// outranks them where they disagree. A database that is still older has all
// of them done by this one pass.
// Version 7: sessions in the home every session starts in are charged to
// whoever was seated at the time, not to whoever owned the home now.
constexpr std::array kDerivedDropped{
    "DELETE FROM meta WHERE key LIKE 'fit.%'",
    // A provider whose shares were never dropped has no generation row, and
    // a report holding its shares holds generation 0: give every provider
    // one first, so the step after moves it.
    "INSERT OR IGNORE INTO meta(key, value) SELECT DISTINCT 'share_generation.' || provider, '0' FROM"
    " (SELECT provider FROM shares UNION SELECT provider FROM share_units UNION SELECT provider FROM share_windows"
    " UNION SELECT provider FROM messages UNION SELECT provider FROM readings)",
    "DELETE FROM shares",
    "DELETE FROM share_units",
    "DELETE FROM share_windows",
    "UPDATE meta SET value = CAST(value AS INTEGER) + 1 WHERE key LIKE 'share_generation.%'",
};

// Version 7 also keeps which account was seated since when.
constexpr std::array kSeats{
    "CREATE TABLE IF NOT EXISTS seat_history(provider TEXT NOT NULL, since INTEGER NOT NULL, account TEXT NOT NULL,"
    " PRIMARY KEY(provider, since))",
    "PRAGMA user_version=7",
};

// Version 8: projects are counted under keys (their repository's name), kept
// per path once given, so the same project on every machine adds up.
constexpr std::array kProjectKeys{
    "CREATE TABLE IF NOT EXISTS project_keys(path TEXT PRIMARY KEY, key TEXT NOT NULL)",
    "PRAGMA user_version=8",
};

// Version 9: the settings that can change while allot runs (the budgets, the
// reserve, names and merges) live in the database rather than in files.
constexpr std::array kSettings{
    "CREATE TABLE IF NOT EXISTS settings(key TEXT PRIMARY KEY, value TEXT NOT NULL)",
    "PRAGMA user_version=9",
};

// Version 10: what a hub keeps besides usage: the machines that push to it,
// and its access keys (only their hashes).
constexpr std::array kHub{
    "CREATE TABLE IF NOT EXISTS machines(machine TEXT PRIMARY KEY, last_push INTEGER NOT NULL)",
    "CREATE TABLE IF NOT EXISTS hub_keys(name TEXT PRIMARY KEY, hash TEXT NOT NULL UNIQUE, created INTEGER NOT NULL,"
    " revoked INTEGER)",
    "PRAGMA user_version=10",
};

// Version 11: a reading knows which machine took it, so two machines that read
// a window in the same millisecond each keep theirs on a hub (a machine's own
// have none). The rows keep their numbers: how far they were pushed to the hub
// is remembered by them.
constexpr std::array kReadingMachines{
    "CREATE TABLE readings_v11(provider TEXT NOT NULL, machine TEXT NOT NULL DEFAULT '', ts INTEGER NOT NULL,"
    " source TEXT NOT NULL, window TEXT NOT NULL, percent REAL NOT NULL, resets_at INTEGER, session TEXT,"
    " account TEXT, PRIMARY KEY(provider, machine, ts, source, window))",
    "INSERT INTO readings_v11(rowid, provider, ts, source, window, percent, resets_at, session, account)"
    " SELECT rowid, provider, ts, source, window, percent, resets_at, session, account FROM readings",
    "DROP TABLE readings",
    "ALTER TABLE readings_v11 RENAME TO readings",
    "CREATE INDEX readings_window_ts ON readings(provider, window, ts)",
    "PRAGMA user_version=11",
};

// Version 12: on a hub, a response knows the account it was answered as (a
// machine's own have none: it works them out). What was pushed before gets the
// account its session was last known to have by then, the best there is: a
// session's return to an earlier account was never kept.
constexpr std::array kMessageAccounts{
    "ALTER TABLE messages ADD COLUMN account TEXT",
    "UPDATE messages SET account = (SELECT s.account FROM session_accounts s WHERE s.provider = messages.provider"
    " AND s.session = messages.session AND s.since <= messages.ts ORDER BY s.since DESC LIMIT 1)"
    " WHERE EXISTS (SELECT 1 FROM machines)",
    "PRAGMA user_version=12",
};

// Version 13: on a hub, a response knows the machine that pushed it, and only
// that machine may correct it, so one agent can't move another's usage. What
// was pushed before gets the one machine whose readings carry its session;
// where no machine, or more than one, did, it gets none, and no push may
// correct it.
constexpr std::array kMessageMachines{
    "ALTER TABLE messages ADD COLUMN machine TEXT",
    "CREATE TEMP TABLE session_machines(provider TEXT NOT NULL, session TEXT NOT NULL, machine TEXT NOT NULL,"
    " PRIMARY KEY(provider, session))",
    "INSERT INTO session_machines SELECT provider, session, MIN(machine) FROM readings"
    " WHERE session IS NOT NULL AND session <> '' AND machine <> '' GROUP BY provider, session"
    " HAVING COUNT(DISTINCT machine) = 1",
    "UPDATE messages SET machine = (SELECT s.machine FROM session_machines s WHERE s.provider = messages.provider"
    " AND s.session = messages.session) WHERE EXISTS (SELECT 1 FROM machines)",
    "DROP TABLE session_machines",
    "PRAGMA user_version=13",
};

// Version 14: a reading's account is part of its key, so two accounts that one
// machine read in the same millisecond each keep theirs (a hub took only the
// first). An unknown account is '' rather than NULL, which never conflicts.
// The rows keep their numbers: how far they were pushed is remembered by them.
constexpr std::array kReadingAccounts{
    "CREATE TABLE readings_v14(provider TEXT NOT NULL, machine TEXT NOT NULL DEFAULT '', ts INTEGER NOT NULL,"
    " source TEXT NOT NULL, window TEXT NOT NULL, percent REAL NOT NULL, resets_at INTEGER, session TEXT,"
    " account TEXT NOT NULL DEFAULT '', PRIMARY KEY(provider, machine, account, ts, source, window))",
    "INSERT INTO readings_v14(rowid, provider, machine, ts, source, window, percent, resets_at, session, account)"
    " SELECT rowid, provider, machine, ts, source, window, percent, resets_at, session, IFNULL(account, '')"
    " FROM readings",
    "DROP TABLE readings",
    "ALTER TABLE readings_v14 RENAME TO readings",
    "CREATE INDEX readings_window_ts ON readings(provider, window, ts)",
    "PRAGMA user_version=14",
};

// Version 15: a guessed project belongs to the transcript folder, not to
// every response whose project happens to be that path.
constexpr std::array kProvisionalFolders{
    "ALTER TABLE messages ADD COLUMN provisional_folder TEXT",
    "CREATE INDEX messages_provisional ON messages(provider, provisional_folder) WHERE provisional_folder IS NOT NULL",
    // v14 replaced every dash with a slash. Reverse that only to find
    // transcripts to replay, never to tag rows by path: a confirmed worktree
    // can share that path. Missing transcripts keep all their old messages.
    "CREATE TEMP TABLE guessed_folders AS SELECT replace(project, '/', '-') AS folder FROM messages"
    " WHERE provider = 'claude' AND machine IS NULL AND NOT EXISTS (SELECT 1 FROM machines)"
    " EXCEPT SELECT key FROM projects WHERE provider = 'claude'",
    "UPDATE files SET offset = 0 WHERE provider = 'claude' AND EXISTS"
    " (SELECT 1 FROM guessed_folders WHERE instr(files.path, '/' || folder || '/') > 0)"
    " AND NOT EXISTS (SELECT 1 FROM projects WHERE provider = 'claude' AND instr(files.path, '/' || key || '/') > 0)",
    "DROP TABLE guessed_folders",
    "PRAGMA user_version=15",
};

// Version 16: the hub keeps the limits accounts hit on a plan that reports no
// percentages, and finds when an account last had a response without reading
// every one of them.
constexpr std::array kLimits{
    "CREATE TABLE IF NOT EXISTS limits(provider TEXT NOT NULL, machine TEXT NOT NULL, account TEXT NOT NULL,"
    " ts INTEGER NOT NULL, session TEXT NOT NULL, model TEXT NOT NULL, code TEXT NOT NULL, retry_at INTEGER NOT NULL,"
    " PRIMARY KEY(provider, account, ts, machine, session, model, code))",
    "CREATE INDEX IF NOT EXISTS messages_account_ts ON messages(provider, account, ts)",
    "PRAGMA user_version=16",
};

// Version 17: a limit knows when the plan resets, where the provider said so.
constexpr std::array kLimitResets{
    "ALTER TABLE limits ADD COLUMN resets_at INTEGER NOT NULL DEFAULT 0",
    "PRAGMA user_version=17",
};

// Version 18: a hub finds where each session changed account without reading
// and sorting every response (a machine's own responses name no account, so
// the index is empty there), and each account's newest reading of a window
// without sorting them all.
constexpr std::array kSessionAccounts{
    "CREATE INDEX IF NOT EXISTS messages_session_account ON messages(provider, IFNULL(machine, ''), session, ts, id,"
    " account) WHERE session IS NOT NULL AND account IS NOT NULL",
    "CREATE INDEX IF NOT EXISTS readings_account_ts ON readings(provider, window, account, ts,"
    " resets_at)",
    "PRAGMA user_version=18",
};

// Runs each statement; false, with the database's message, at the first that fails.
template <typename Statements> bool execAll(QSqlQuery &q, const Statements &statements, QString *error) {
    const auto *const failed = std::find_if(statements.cbegin(), statements.cend(),
                                            [&q](const char *statement) { return !q.exec(statement); });
    if (failed == statements.cend())
        return true;
    *error = q.lastError().text();
    return false;
}

}  // namespace

bool SqliteStore::migrate() {
    QSqlQuery q(m_db);
    run(q, "PRAGMA journal_mode=WAL");
    run(q, "PRAGMA synchronous=NORMAL");
    run(q, "PRAGMA user_version");
    const int version = q.next() ? q.value(0).toInt() : 0;
    if (!execAll(q, kShareTables, &m_error))
        return false;
    if (version >= 18)
        return true;
    return upgrade(q);
}

bool SqliteStore::upgrade(QSqlQuery &q) {
    if (!q.exec("BEGIN IMMEDIATE")) {
        m_error = q.lastError().text();
        return false;
    }
    // Another process that opened the same older database at the same time
    // may have upgraded it while this one waited for the lock: the version is
    // read again under the lock, and only the steps still missing are taken.
    run(q, "PRAGMA user_version");
    const int version = q.next() ? q.value(0).toInt() : 0;
    // A step brings a database older than `to` up to it.
    const auto step = [this, &q, version](int to, const auto &statements) {
        return version >= to || execAll(q, statements, &m_error);
    };
    const bool done = step(1, kSchema) && step(2, kAccounts) && step(3, kProviders) && step(11, kDerivedDropped)
                      && step(7, kSeats) && step(8, kProjectKeys) && step(9, kSettings) && step(10, kHub)
                      && step(11, kReadingMachines) && step(12, kMessageAccounts) && step(13, kMessageMachines)
                      && step(14, kReadingAccounts) && step(15, kProvisionalFolders) && step(16, kLimits)
                      && step(17, kLimitResets) && step(18, kSessionAccounts);
    if (!done) {
        run(q, "ROLLBACK");
        return false;
    }
    if (!q.exec("COMMIT")) {
        m_error = q.lastError().text();
        return false;
    }
    return true;
}

QString SqliteStore::meta(const QString &key) const {
    QSqlQuery q(m_db);
    prepare(q, "SELECT value FROM meta WHERE key = ?");
    q.addBindValue(key);
    return q.exec() && q.next() ? q.value(0).toString() : QString();
}

std::optional<QString> SqliteStore::setting(const QString &key) const {
    std::optional<QString> value;
    if (!readSetting(key, value).ok())
        return std::nullopt;
    return value;
}

Outcome SqliteStore::readSetting(const QString &key, std::optional<QString> &value) const {
    value.reset();
    QSqlQuery q(m_db);
    prepare(q, "SELECT value FROM settings WHERE key = ?");
    q.addBindValue(key);
    if (!q.exec())
        return Outcome::failure(toStd(QStringLiteral("Can't read the setting %1: %2").arg(key, q.lastError().text())));
    if (q.next())
        value = q.value(0).toString();
    return {};
}

bool SqliteStore::setSetting(const QString &key, const QString &value) {
    QSqlQuery q(m_db);
    prepare(q, "INSERT OR REPLACE INTO settings(key, value) VALUES(?, ?)");
    q.addBindValue(key);
    q.addBindValue(value);
    return q.exec();
}

void SqliteStore::setMeta(const QString &key, const QString &value) {
    QSqlQuery q(m_db);
    prepare(q, "INSERT OR REPLACE INTO meta(key, value) VALUES(?, ?)");
    q.addBindValue(key);
    q.addBindValue(value);
    run(q);
}

QString SqliteStore::sessionSql(Sessions sessions, const QString &prefix) {
    if (sessions == Sessions::AsStored)
        return prefix + "session";
    // No session is none, on any machine; an empty one is still a session,
    // and one machine's alone. The machine goes first in hex, which has no
    // ':', so the first ':' ends it whatever either name holds, and two
    // machines' sessions are never read as one.
    return QStringLiteral("CASE WHEN %1session IS NULL THEN NULL"
                          " ELSE hex(IFNULL(%1machine, '')) || ':' || %1session END")
        .arg(prefix);
}

std::vector<Message> SqliteStore::messages(const std::string &provider, std::int64_t since) const {
    return messages(provider, since, Sessions::AsStored);
}

namespace {
// The responses a SELECT for readMessages() starts with; its WHERE follows.
QString messagesSql(SqliteStore::Sessions sessions) {
    return "SELECT m.ts, COALESCE(k.key, m.project), m.family, m.model, m.input, m.output, m.cw5m, m.cw1h, m.cr, "
           + SqliteStore::sessionSql(sessions, "m.")
           + ", m.account FROM messages m LEFT JOIN project_keys k ON k.path = m.project";
}

std::vector<Message> readMessages(QSqlQuery &q) {
    std::vector<Message> rows;
    run(q);
    // loop bound: one pass for each stored response the query finds
    while (q.next()) {
        Message m;
        m.ts = q.value(0).toLongLong();
        m.project = toStd(q.value(1).toString());
        m.family = readOptionalText(q.value(2));
        m.model = readOptionalText(q.value(3));
        m.tokens = {q.value(4).toLongLong(), q.value(5).toLongLong(), q.value(6).toLongLong(), q.value(7).toLongLong(),
                    q.value(8).toLongLong()};
        m.session = readOptionalText(q.value(9));
        m.recordedAccount = readOptionalText(q.value(10));
        rows.push_back(std::move(m));
    }
    return rows;
}
}  // namespace

std::vector<Message> SqliteStore::messages(const std::string &provider, std::int64_t since, Sessions sessions) const {
    QSqlQuery q(m_db);
    // Read once, front to back: Qt keeps no copy of the rows gone by.
    q.setForwardOnly(true);
    prepare(q, messagesSql(sessions) + " WHERE m.provider = ? AND m.ts >= ? ORDER BY m.ts");
    q.addBindValue(toQt(provider));
    q.addBindValue(sqlInt(since));
    return readMessages(q);
}

std::vector<Message> SqliteStore::messagesOf(const std::string &provider, const std::set<std::string> &projects) const {
    return messagesOf(provider, projects, Sessions::AsStored);
}

std::vector<Message> SqliteStore::messagesOf(const std::string &provider, const std::set<std::string> &projects,
                                             Sessions sessions) const {
    if (projects.empty())
        return {};
    // A project is a key, or a path that has none; the index finds either by the paths stored.
    const QString marks = QStringList(static_cast<qsizetype>(projects.size()), QStringLiteral("(?)")).join(", ");
    QSqlQuery q(m_db);
    q.setForwardOnly(true);
    prepare(q, "WITH named(project) AS (VALUES " + marks + ") " + messagesSql(sessions)
                   + " WHERE m.project IN (SELECT project FROM named UNION SELECT path FROM project_keys"
                     " WHERE key IN (SELECT project FROM named)) AND +m.provider = ?"
                     " AND COALESCE(k.key, m.project) IN (SELECT project FROM named) ORDER BY m.ts");
    for (const std::string &project : projects)
        q.addBindValue(toQt(project));
    q.addBindValue(toQt(provider));
    return readMessages(q);
}

std::vector<ProjectTotal> SqliteStore::projectTotals(const std::string &provider) const {
    std::vector<ProjectTotal> totals;
    QSqlQuery q(m_db);
    prepare(q, "SELECT COALESCE(k.key, m.project) AS p, SUM(m.input), SUM(m.output), SUM(m.cw5m), SUM(m.cw1h),"
               " SUM(m.cr), MAX(m.ts) FROM messages m LEFT JOIN project_keys k ON k.path = m.project"
               " WHERE m.provider = ? GROUP BY p");
    q.addBindValue(toQt(provider));
    run(q);
    while (q.next())
        totals.push_back({toStd(q.value(0).toString()),
                          {q.value(1).toLongLong(), q.value(2).toLongLong(), q.value(3).toLongLong(),
                           q.value(4).toLongLong(), q.value(5).toLongLong()},
                          q.value(6).toLongLong()});
    return totals;
}

std::int64_t SqliteStore::lastMessageAt(const std::string &provider, const std::string &session) const {
    return lastMessageAt(provider, session, Sessions::AsStored);
}

std::int64_t SqliteStore::lastMessageAt(const std::string &provider, const std::string &session,
                                        Sessions sessions) const {
    QSqlQuery q(m_db);
    prepare(q, "SELECT MAX(ts) FROM messages WHERE provider = ? AND " + sessionSql(sessions) + " = ?");
    q.addBindValue(toQt(provider));
    q.addBindValue(toQt(session));
    return q.exec() && q.next() ? q.value(0).toLongLong() : 0;
}

std::int64_t SqliteStore::firstMessageAt(const std::string &provider) const {
    QSqlQuery q(m_db);
    prepare(q, "SELECT MIN(ts) FROM messages WHERE provider = ?");
    q.addBindValue(toQt(provider));
    return q.exec() && q.next() ? q.value(0).toLongLong() : 0;
}

std::vector<Reading> SqliteStore::readings(const ReadingQuery &query) const {
    return readings(query, Sessions::AsStored);
}

std::vector<Reading> SqliteStore::readings(const ReadingQuery &query, Sessions sessions) const {
    std::vector<Reading> readings;
    QString where = " WHERE provider = ? AND window = ? AND ts >= ?";
    if (!query.source.empty())
        where += " AND source = ?";
    if (query.withAccount)
        where += " AND account <> ''";
    if (query.withReset)
        where += " AND resets_at > 0";
    if (query.atLeast >= 0)
        where += " AND percent >= ?";
    QString sql = "SELECT ts, percent, resets_at, source, IFNULL(" + sessionSql(sessions)
                  + ", ''), IFNULL(account, '') FROM readings" + where;
    if (query.newest)
        sql += " AND (account, ts) IN (SELECT account, MAX(ts) FROM readings" + where + " GROUP BY account)";
    sql += " ORDER BY ts, rowid";
    QSqlQuery q(m_db);
    q.setForwardOnly(true);
    prepare(q, sql);
    // The newest are looked for under the same conditions, so those are bound again.
    for (int bound = 0; bound < (query.newest ? 2 : 1); ++bound) {
        q.addBindValue(toQt(query.provider));
        q.addBindValue(toQt(query.window));
        q.addBindValue(sqlInt(query.since));
        if (!query.source.empty())
            q.addBindValue(toQt(query.source));
        if (query.atLeast >= 0)
            q.addBindValue(query.atLeast);
    }
    if (!q.exec())
        return readings;
    while (q.next())
        readings.push_back({q.value(0).toLongLong(), query.window, q.value(1).toDouble(), q.value(2).toLongLong(),
                            toStd(q.value(3).toString()), toStd(q.value(4).toString()), toStd(q.value(5).toString()),
                            query.provider});
    return readings;
}

std::optional<Reading> SqliteStore::latestReading(const Reading &series) const {
    return latestReading(series, Sessions::AsStored);
}

std::optional<Reading> SqliteStore::latestReading(const Reading &series, Sessions sessions) const {
    QSqlQuery q(m_db);
    prepare(q, "SELECT ts, percent, resets_at FROM readings WHERE provider = ? AND window = ? AND source = ?"
               " AND IFNULL(account, '') = ? AND IFNULL("
                   + sessionSql(sessions) + ", '') = ? ORDER BY ts DESC LIMIT 1");
    q.addBindValue(toQt(series.provider));
    q.addBindValue(toQt(series.window));
    q.addBindValue(toQt(series.source));
    // A reading without a session is stored as NULL (and, before version 14,
    // one without an account was too); the query compares IFNULL(..., '')
    // with '', so it binds '' (toQt is never null) where the reading has none.
    q.addBindValue(toQt(series.account));
    q.addBindValue(toQt(series.session));
    if (!q.exec() || !q.next())
        return std::nullopt;
    Reading latest = series;
    latest.ts = q.value(0).toLongLong();
    latest.percent = q.value(1).toDouble();
    latest.resetsAt = q.value(2).toLongLong();
    return latest;
}

std::vector<SessionAccount> SqliteStore::sessionAccounts(const std::string &provider) const {
    std::vector<SessionAccount> rows;
    QSqlQuery q(m_db);
    prepare(q, "SELECT session, account, since FROM session_accounts WHERE provider = ?");
    q.addBindValue(toQt(provider));
    run(q);
    while (q.next())
        rows.push_back({toStd(q.value(0).toString()), toStd(q.value(1).toString()), q.value(2).toLongLong(), provider});
    return rows;
}

std::vector<SeatChange> SqliteStore::seatChanges(const std::string &provider) const {
    std::vector<SeatChange> rows;
    QSqlQuery q(m_db);
    prepare(q, "SELECT since, account FROM seat_history WHERE provider = ? ORDER BY since");
    q.addBindValue(toQt(provider));
    run(q);
    while (q.next())
        rows.push_back({q.value(0).toLongLong(), toStd(q.value(1).toString()), provider});
    return rows;
}

bool SqliteStore::observeSeat(const std::string &provider, const SeatObserver &observer) {
    // The write lock is taken first and held to the end, so what the observer
    // reads of the registry is newer than every seat already written.
    QSqlQuery q(m_db);
    if (!q.exec("BEGIN IMMEDIATE"))
        return false;
    const std::vector<SeatChange> added = observer(seatChanges(provider));
    bool written = !added.empty();
    for (const SeatChange &change : added) {
        prepare(q, "INSERT INTO seat_history(provider, since, account) VALUES(?, ?, ?)"
                   " ON CONFLICT(provider, since) DO NOTHING");
        q.addBindValue(toQt(provider));
        q.addBindValue(sqlInt(change.since));
        q.addBindValue(toQt(change.account));
        written = q.exec() && written;
    }
    if (written && q.exec("COMMIT"))
        return true;
    run(q, "ROLLBACK");
    return false;
}

bool SqliteStore::insertReading(const Reading &reading) { return writeReading(reading, nullptr); }

// Whether the row is new; *failed is set when the write itself went wrong
// (a duplicate is not a failure).
bool SqliteStore::writeReading(const Reading &reading, bool *failed) {
    // A reading must say where it came from and which window it is of.
    if (reading.source.empty() || reading.window.empty()) {
        if (failed != nullptr)
            *failed = true;
        return false;
    }
    QSqlQuery q(m_db);
    prepare(q,
            "INSERT INTO readings(provider, ts, source, window, percent, resets_at, session, account)"
            " VALUES(?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(provider, machine, account, ts, source, window) DO NOTHING");
    q.addBindValue(toQt(reading.provider));
    q.addBindValue(sqlInt(reading.ts));
    q.addBindValue(toQt(reading.source));
    q.addBindValue(toQt(reading.window));
    q.addBindValue(reading.percent);
    q.addBindValue(sqlInt(reading.resetsAt));
    q.addBindValue(reading.session.empty() ? QVariant() : QVariant(toQt(reading.session)));
    // Never NULL: the account is part of the key, and NULLs never conflict.
    q.addBindValue(toQt(reading.account));
    const bool ran = q.exec();
    if (failed != nullptr)
        *failed = !ran;
    return ran && q.numRowsAffected() > 0;
}

void SqliteStore::recordSession(const SessionAccount &session) {
    // A session's latest account wins from the moment it was first seen
    // running as it; a resumed session that switched gets a new row.
    QSqlQuery q(m_db);
    prepare(q, "INSERT INTO session_accounts(provider, session, account, since) VALUES(?, ?, ?, ?)"
               " ON CONFLICT(provider, session, account) DO NOTHING");
    q.addBindValue(toQt(session.provider));
    q.addBindValue(toQt(session.session));
    q.addBindValue(toQt(session.account));
    q.addBindValue(sqlInt(session.since));
    run(q);
}

CachedFit SqliteStore::load(const std::string &provider, const std::string &account, const std::string &window) const {
    const QString key = "fit." + toQt(provider) + "." + toQt(account) + "." + toQt(window);
    return {fitFromJson(QJsonDocument::fromJson(meta(key).toUtf8()).object()), meta(key + ".at").toLongLong()};
}

void SqliteStore::save(const std::string &provider, const std::string &account, const std::string &window,
                       const CachedFit &cached) {
    const QString key = "fit." + toQt(provider) + "." + toQt(account) + "." + toQt(window);
    setMeta(key, QString::fromUtf8(QJsonDocument(fitJson(cached.fit)).toJson(QJsonDocument::Compact)));
    setMeta(key + ".at", QString::number(cached.at));
}

WindowShares SqliteStore::loadShares(const std::string &providerId, const std::string &accountId,
                                     const std::string &windowId) const {
    const QString provider = toQt(providerId);
    const QString account = toQt(accountId);
    const QString window = toQt(windowId);
    WindowShares shares;
    // One read transaction, so the start, percentages and counted units all
    // come from the same saved state even when another process saves between.
    QSqlQuery tx(m_db);
    const bool inTx = tx.exec("BEGIN");
    const auto end = qScopeGuard([&] {
        if (inTx)
            run(tx, "COMMIT");
    });
    // Read first, so every return (an empty window included) carries it.
    shares.generation = shareGeneration(provider);
    QSqlQuery q(m_db);
    prepare(q, "SELECT start FROM share_windows WHERE provider = ? AND account = ? AND window = ?");
    q.addBindValue(provider);
    q.addBindValue(account);
    q.addBindValue(window);
    if (!q.exec()) {
        shares.failed = true;
        return shares;
    }
    if (!q.next())
        return shares;
    shares.start = q.value(0).toLongLong();
    q.finish();
    prepare(q, "SELECT project, percent FROM shares WHERE provider = ? AND account = ? AND window = ?");
    q.addBindValue(provider);
    q.addBindValue(account);
    q.addBindValue(window);
    if (q.exec())
        while (q.next())
            shares.projects[toStd(q.value(0).toString())].percent = q.value(1).toDouble();
    else
        shares.failed = true;
    // A fetch that failed part-way ends the loop like the end of the rows.
    shares.failed = shares.failed || q.lastError().isValid();
    q.finish();
    prepare(q, "SELECT project, family, units FROM share_units WHERE provider = ? AND account = ? AND window = ?");
    q.addBindValue(provider);
    q.addBindValue(account);
    q.addBindValue(window);
    if (q.exec())
        while (q.next())
            shares.projects[toStd(q.value(0).toString())].counted[toStd(q.value(1).toString())] = q.value(2).toDouble();
    else
        shares.failed = true;
    shares.failed = shares.failed || q.lastError().isValid();
    return shares;
}

std::int64_t SqliteStore::shareGeneration(const QString &provider) const {
    return meta("share_generation." + provider).toLongLong();
}

bool SqliteStore::dropShares(const QString &provider) {
    for (const char *table : {"shares", "share_units", "share_windows"}) {
        QSqlQuery q(m_db);
        prepare(q, QString("DELETE FROM %1 WHERE provider = ?").arg(table));
        q.addBindValue(provider);
        if (!q.exec())
            return false;
    }
    QSqlQuery bump(m_db);
    prepare(bump, "INSERT OR REPLACE INTO meta(key, value) VALUES(?, ?)");
    bump.addBindValue("share_generation." + provider);
    bump.addBindValue(QString::number(shareGeneration(provider) + 1));
    return bump.exec();
}

std::map<std::string, std::string> SqliteStore::projectKeys() const {
    std::map<std::string, std::string> keys;
    QSqlQuery q(m_db);
    prepare(q, "SELECT path, key FROM project_keys");
    run(q);
    while (q.next())
        keys.insert_or_assign(toStd(q.value(0).toString()), toStd(q.value(1).toString()));
    return keys;
}

std::vector<std::string> SqliteStore::unkeyedProjects() const {
    std::vector<std::string> paths;
    QSqlQuery q(m_db);
    prepare(q, "SELECT DISTINCT m.project FROM messages m LEFT JOIN project_keys k ON k.path = m.project"
               " WHERE k.path IS NULL");
    run(q);
    while (q.next())
        paths.push_back(toStd(q.value(0).toString()));
    return paths;
}

namespace {
// Keys one path, unless it has a key; true when it was keyed now.
bool writeProjectKey(const QSqlDatabase &db, const QString &path, const QString &key, bool *failed) {
    QSqlQuery q(db);
    prepare(q, "INSERT OR IGNORE INTO project_keys(path, key) VALUES(?, ?)");
    q.addBindValue(path);
    q.addBindValue(key);
    if (!q.exec()) {
        *failed = true;
        return false;
    }
    if (q.numRowsAffected() <= 0)
        return false;
    // The alerts already given under the path count for the key, so they
    // aren't given again. They are kept as "<account>:<path>" (or the bare
    // path), and the account stays. (One the key has had already stays.)
    prepare(q, "UPDATE OR IGNORE notified SET project = substr(project, 1, length(project) - length(?)) || ?"
               " WHERE project = ? OR (substr(project, -length(?)) = ? AND substr(project, -length(?) - 1, 1) = ':')");
    for (const QString &value : {path, key, path, path, path, path})
        q.addBindValue(value);
    *failed = !q.exec() || *failed;
    return true;
}
}  // namespace

bool SqliteStore::addProjectKeys(const std::map<std::string, std::string> &keys) {
    QSqlQuery tx(m_db);
    if (!tx.exec("BEGIN IMMEDIATE"))
        return false;
    bool failed = false;
    bool added = false;
    for (const auto &[path, key] : keys) {
        if (!writeProjectKey(m_db, toQt(path), toQt(key), &failed))
            continue;
        added = true;
        failed = !pushAgain(toQt(path)) || failed;
    }
    // Shares were worked out under the paths: every provider's are dropped,
    // so its next report works them out under the keys.
    QSqlQuery providers(m_db);
    prepare(providers, "SELECT DISTINCT provider FROM messages");
    failed = !providers.exec() || failed;
    while (added && !failed && providers.next())
        failed = !dropShares(providers.value(0).toString());
    if (failed) {
        run(tx, "ROLLBACK");
        return false;
    }
    return tx.exec("COMMIT");
}

bool SqliteStore::projectKeysRepaired() const { return !meta("project_keys_repaired").isEmpty(); }

bool SqliteStore::repairProjectKeys(const std::map<std::string, std::string> &keys) {
    QSqlQuery tx(m_db);
    if (!tx.exec("BEGIN IMMEDIATE"))
        return false;
    QSqlQuery q(m_db);
    prepare(q, "UPDATE project_keys SET key = ? WHERE path = ?");
    bool done = std::all_of(keys.begin(), keys.end(), [this, &q](const auto &entry) {
        q.addBindValue(toQt(entry.second));
        q.addBindValue(toQt(entry.first));
        return q.exec() && pushAgain(toQt(entry.first));
    });
    QSqlQuery providers(m_db);
    prepare(providers, "SELECT DISTINCT provider FROM messages");
    done = done && providers.exec();
    while (done && !keys.empty() && providers.next())
        done = dropShares(providers.value(0).toString());
    QSqlQuery mark(m_db);
    done = done && mark.exec("INSERT OR REPLACE INTO meta(key, value) VALUES('project_keys_repaired', '1')");
    // A commit that fails leaves the transaction open, so it is rolled back too.
    if (done && tx.exec("COMMIT"))
        return true;
    run(tx, "ROLLBACK");
    return false;
}

bool SqliteStore::clearShares(const std::string &providerId) {
    // One write transaction, as a save is, so a writer can't slip a save of
    // old shares in between the delete and the new generation.
    QSqlQuery tx(m_db);
    if (!tx.exec("BEGIN IMMEDIATE"))
        return false;
    if (!dropShares(toQt(providerId))) {
        run(tx, "ROLLBACK");
        return false;
    }
    return tx.exec("COMMIT");
}

namespace {

// The window whose shares are written: the three keys every statement binds.
struct ShareKey {
    QString provider;
    QString account;
    QString window;
    void bind(QSqlQuery &q) const {
        q.addBindValue(provider);
        q.addBindValue(account);
        q.addBindValue(window);
    }
};

// When the stored window started; nothing if none is stored.
std::optional<std::int64_t> storedWindowStart(const QSqlDatabase &db, const ShareKey &key) {
    QSqlQuery q(db);
    prepare(q, "SELECT start FROM share_windows WHERE provider = ? AND account = ? AND window = ?");
    key.bind(q);
    std::optional<std::int64_t> stored;
    if (q.exec() && q.next())
        stored = q.value(0).toLongLong();
    q.finish();
    return stored;
}

// Drops the stored shares of a window that was replaced by a later one, or
// that the plan's reading fell below.
bool dropWindowShares(const QSqlDatabase &db, const ShareKey &key) {
    bool allWritten = true;
    QSqlQuery q(db);
    for (const char *table : {"shares", "share_units"}) {
        prepare(q, QString("DELETE FROM %1 WHERE provider = ? AND account = ? AND window = ?").arg(table));
        key.bind(q);
        allWritten = q.exec() && allWritten;
        q.finish();
    }
    return allWritten;
}

bool writeWindowStart(const QSqlDatabase &db, const ShareKey &key, std::int64_t start) {
    QSqlQuery q(db);
    prepare(q, "INSERT INTO share_windows(provider, account, window, start) VALUES(?, ?, ?, ?)"
               " ON CONFLICT(provider, account, window) DO UPDATE SET start = excluded.start");
    key.bind(q);
    q.addBindValue(sqlInt(start));
    const bool written = q.exec();
    q.finish();
    return written;
}

// What is stored now (nothing, for a window that was just replaced), read
// under the write lock. False when it could not all be read.
bool readStoredShares(const QSqlDatabase &db, const ShareKey &key, WindowShares *current) {
    QSqlQuery q(db);
    prepare(q, "SELECT project, percent FROM shares WHERE provider = ? AND account = ? AND window = ?");
    key.bind(q);
    if (q.exec())
        while (q.next())
            current->projects[toStd(q.value(0).toString())].percent = q.value(1).toDouble();
    const bool read = q.lastError().type() == QSqlError::NoError;
    q.finish();
    return read;
}

// Writes each project's share and its counted units, never lowering either.
bool writeProjectShares(const QSqlDatabase &db, const ShareKey &key, const WindowShares &shares,
                        const std::map<std::string, double> &percents) {
    bool allWritten = true;
    QSqlQuery q(db);
    for (const auto &[project, share] : shares.projects) {
        prepare(q, "INSERT INTO shares(provider, account, window, project, percent) VALUES(?, ?, ?, ?, ?)"
                   " ON CONFLICT(provider, account, window, project) DO UPDATE SET"
                   " percent = max(percent, excluded.percent)");
        key.bind(q);
        q.addBindValue(toQt(project));
        q.addBindValue(percents.at(project));
        allWritten = q.exec() && allWritten;
        q.finish();
        for (const auto &[family, units] : share.counted) {
            prepare(q, "INSERT INTO share_units(provider, account, window, project, family, units)"
                       " VALUES(?, ?, ?, ?, ?, ?)"
                       " ON CONFLICT(provider, account, window, project, family) DO UPDATE SET"
                       " units = max(units, excluded.units)");
            key.bind(q);
            q.addBindValue(toQt(project));
            q.addBindValue(toQt(family));
            q.addBindValue(units);
            allWritten = q.exec() && allWritten;
            q.finish();
        }
    }
    return allWritten;
}

}  // namespace

WindowShares SqliteStore::saveShares(const std::string &providerId, const std::string &accountId,
                                     const std::string &windowId, const WindowShares &shares, double reading) {
    const ShareKey key{toQt(providerId), toQt(accountId), toQt(windowId)};
    // The daemon, the hook, the status line, MCP and the window all report in
    // processes of their own, so a writer can be working from a report that
    // is older than what is stored. Every value is written as the larger of
    // the two, in one write transaction (BEGIN IMMEDIATE, as for alerts), so
    // a stale writer can't lower a share or what it was worked out from,
    // unless the plan's reading fell below what is stored (replacesStored). A
    // window that starts later replaces the stored one; one that starts
    // earlier is a stale writer's, and is dropped. Resets drift by up to two
    // hours between sources, so starts that close are the same window.
    QSqlQuery tx(m_db);
    WindowShares failed = shares;
    failed.failed = true;
    if (!tx.exec("BEGIN IMMEDIATE"))
        return failed;
    // Shares worked out before a repair of the usage rows carry the old
    // attribution: the save is refused (not an error), and the next report
    // saves fresh ones.
    if (shareGeneration(key.provider) != shares.generation) {
        run(tx, "ROLLBACK");
        return shares;
    }
    const std::optional<std::int64_t> stored = storedWindowStart(m_db, key);
    const bool same = stored && std::llabs(*stored - shares.start) <= 2LL * 3600 * 1000;
    if (stored && !same && *stored > shares.start) {
        run(tx, "ROLLBACK");
        return shares;
    }
    bool allWritten = !stored || same || dropWindowShares(m_db, key);
    allWritten = (same || writeWindowStart(m_db, key, shares.start)) && allWritten;
    // The room the reading leaves is what these shares were not already spent
    // against by another report.
    WindowShares current;
    // Without all of what is stored the room can't be worked out: store
    // nothing rather than something over the reading.
    if (!readStoredShares(m_db, key, &current)) {
        run(tx, "ROLLBACK");
        return failed;
    }
    if (same && replacesStored(current, shares, reading)) {
        allWritten = dropWindowShares(m_db, key) && allWritten;
        current.projects.clear();
    }
    const std::map<std::string, double> percents = roomedPercents(current, shares, reading);
    allWritten = writeProjectShares(m_db, key, shares, percents) && allWritten;
    // Read back what is stored while the write lock still holds, so another
    // process replacing the window after the commit can't be returned as ours.
    // (loadShares' own BEGIN is refused inside this transaction, and it reads
    // through it.)
    WindowShares saved;
    if (allWritten)
        saved = loadShares(providerId, accountId, windowId);
    if (!tx.exec(allWritten ? "COMMIT" : "ROLLBACK")) {
        run(tx, "ROLLBACK");
        return failed;
    }
    return allWritten && !saved.failed ? saved : failed;
}

bool SqliteStore::firstTime(const Alert &alert) {
    // A window's reset time is read from the plan, and successive readings
    // (statusline, Omarchy, a limit message) disagree on it by seconds.
    // Keying on the exact value made each drift look like a new window, so
    // the alert repeated. Windows are at least 5 hours apart, so a reset
    // within 2 hours of a recorded one (the tolerance the report uses too) is
    // the same window.
    // Two daemons can run at once (nothing locks `allot daemon` to one
    // instance), so the lookup and the insert happen in one write
    // transaction: BEGIN IMMEDIATE takes SQLite's write lock first, and the
    // second process waits (the busy timeout) and then sees the first one's
    // row. Only the process that inserted sends. If the database is
    // unavailable, skip the alert: one missed alert beats a flood.
    QSqlQuery tx(m_db);
    if (!tx.exec("BEGIN IMMEDIATE"))
        return false;
    bool claimed = false;
    QSqlQuery seen(m_db);
    prepare(seen, "SELECT 1 FROM notified WHERE provider = ? AND project = ? AND window = ? AND level = ?"
                  " AND ABS(resets_at - ?) <= ? LIMIT 1");
    seen.addBindValue(toQt(alert.provider));
    seen.addBindValue(toQt(alert.project));
    seen.addBindValue(toQt(alert.window));
    seen.addBindValue(alert.level);
    seen.addBindValue(sqlInt(alert.resetsAt));
    seen.addBindValue(2LL * 3600 * 1000);
    if (seen.exec() && !seen.next()) {
        seen.finish();
        QSqlQuery q(m_db);
        prepare(q, "INSERT INTO notified(provider, project, window, resets_at, level) VALUES(?, ?, ?, ?, ?)"
                   " ON CONFLICT(provider, project, window, resets_at, level) DO NOTHING");
        q.addBindValue(toQt(alert.provider));
        q.addBindValue(toQt(alert.project));
        q.addBindValue(toQt(alert.window));
        q.addBindValue(sqlInt(alert.resetsAt));
        q.addBindValue(alert.level);
        claimed = q.exec() && q.numRowsAffected() > 0;
    }
    seen.finish();
    if (!tx.exec(claimed ? "COMMIT" : "ROLLBACK")) {
        run(tx, "ROLLBACK");
        claimed = false;
    }
    return claimed;
}

std::int64_t SqliteStore::offset(const std::string &path) const {
    QSqlQuery q(m_db);
    prepare(q, "SELECT size, offset FROM files WHERE path = ?");
    q.addBindValue(toQt(path));
    return q.exec() && q.next() ? q.value(1).toLongLong() : 0;
}

std::map<std::string, std::int64_t> SqliteStore::offsets() const {
    std::map<std::string, std::int64_t> offsets;
    QSqlQuery q(m_db);
    run(q, "SELECT path, offset FROM files");
    while (q.next())
        offsets.insert_or_assign(toStd(q.value(0).toString()), q.value(1).toLongLong());
    return offsets;
}

std::map<std::string, std::string> SqliteStore::projectFolders(const std::string &provider) const {
    std::map<std::string, std::string> projects;
    QSqlQuery q(m_db);
    prepare(q, "SELECT key, path FROM projects WHERE provider = ?");
    q.addBindValue(toQt(provider));
    run(q);
    while (q.next())
        projects.insert_or_assign(toStd(q.value(0).toString()), toStd(q.value(1).toString()));
    return projects;
}

namespace {

// Links each folder to its project, and moves the rows written under the
// folder's provisional name.
bool writeProjectLink(const QSqlDatabase &db, const ScanBatch &batch, const ProjectLink &link) {
    QSqlQuery q(db);
    if (link.path.empty()) {
        prepare(q, "DELETE FROM projects WHERE provider = ? AND key = ?");
        q.addBindValue(toQt(batch.provider));
        q.addBindValue(toQt(link.folder));
        return q.exec();
    }
    prepare(q, "INSERT OR REPLACE INTO projects(provider, key, path) VALUES(?, ?, ?)");
    q.addBindValue(toQt(batch.provider));
    q.addBindValue(toQt(link.folder));
    q.addBindValue(toQt(link.path));
    if (!q.exec())
        return false;
    // Rows written before the folder's real path was known used the
    // provisional name; move them over.
    if (link.provisional.empty())
        prepare(
            q,
            "UPDATE messages SET project = ?, provisional_folder = NULL WHERE provider = ? AND provisional_folder = ?");
    else
        prepare(q, "UPDATE messages SET project = ? WHERE provider = ? AND project = ?");
    q.addBindValue(toQt(link.path));
    q.addBindValue(toQt(batch.provider));
    q.addBindValue(toQt(link.provisional.empty() ? link.folder : link.provisional));
    return q.exec();
}

bool writeProjectLinks(const QSqlDatabase &db, const ScanBatch &batch) {
    return std::all_of(batch.projects.begin(), batch.projects.end(),
                       [&](const ProjectLink &link) { return writeProjectLink(db, batch, link); });
}

// Stores the batch's responses; false if one is refused. `stored` counts them.
bool writeMessages(const QSqlDatabase &db, const ScanBatch &batch, int *stored) {
    QSqlQuery insert(db);
    prepare(
        insert,
        "INSERT OR REPLACE INTO messages(provider, id, ts, project, session, model, family, input, output, cw5m, cw1h,"
        " cr, account, provisional_folder) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
    const QVariant folder = batch.provisionalFolder.empty() ? QVariant() : QVariant(toQt(batch.provisionalFolder));
    for (const Message &m : batch.messages) {
        // A response must name itself and its project; refusing it here keeps
        // the whole batch unstored, as the NOT NULL columns always did.
        if (m.id.empty() || m.project.empty())
            return false;
        insert.addBindValue(toQt(batch.provider));
        insert.addBindValue(toQt(m.id));
        insert.addBindValue(sqlInt(m.ts));
        insert.addBindValue(toQt(m.project));
        insert.addBindValue(optionalText(m.session));
        insert.addBindValue(optionalText(m.model));
        insert.addBindValue(optionalText(m.family));
        insert.addBindValue(sqlInt(m.tokens.input));
        insert.addBindValue(sqlInt(m.tokens.output));
        insert.addBindValue(sqlInt(m.tokens.cacheWrite5m));
        insert.addBindValue(sqlInt(m.tokens.cacheWrite1h));
        insert.addBindValue(sqlInt(m.tokens.cacheRead));
        insert.addBindValue(optionalText(m.recordedAccount));
        insert.addBindValue(folder);
        if (!insert.exec())
            return false;
        ++*stored;
    }
    return true;
}

}  // namespace

int SqliteStore::commit(const ScanBatch &batch) {
    if (!m_db.transaction())
        return -1;
    // All or nothing: one failed write undoes the batch, including the file's
    // offset, so the next scan reads the same lines again instead of losing them.
    const auto abandon = [this] {
        static_cast<void>(m_db.rollback());  // nothing more to undo
        return -1;
    };
    // Shares only grow within a window, so ones held from the old
    // attribution would outlive the repair: drop them with it.
    if (batch.reattributed && !dropShares(toQt(batch.provider)))
        return abandon();
    if (!writeProjectLinks(m_db, batch))
        return abandon();
    int stored = 0;
    if (!writeMessages(m_db, batch, &stored))
        return abandon();
    for (const Reading &reading : batch.readings) {
        bool failed = false;
        writeReading(reading, &failed);
        if (failed)
            return abandon();
    }
    QSqlQuery done(m_db);
    prepare(done, "INSERT OR REPLACE INTO files(provider, path, size, offset) VALUES(?, ?, ?, ?)");
    done.addBindValue(toQt(batch.provider));
    done.addBindValue(toQt(batch.path));
    done.addBindValue(sqlInt(batch.size));
    done.addBindValue(sqlInt(batch.offset));
    if (!done.exec() || !m_db.commit())
        return abandon();
    return stored;
}

Outgoing SqliteStore::pending(const std::string &provider, const PushCursor &after, int limit) const {
    Outgoing rows;
    QSqlQuery q(m_db);
    prepare(q,
            "SELECT m.rowid, m.id, m.ts, COALESCE(k.key, m.project), m.session, m.model, m.family, m.input,"
            " m.output, m.cw5m, m.cw1h, m.cr, m.account FROM messages m LEFT JOIN project_keys k ON k.path = m.project"
            " WHERE m.provider = ? AND m.rowid > ? AND (k.key IS NOT NULL OR m.project NOT LIKE '/%')"
            " ORDER BY m.rowid LIMIT ?");
    q.addBindValue(toQt(provider));
    q.addBindValue(sqlInt(after.messages));
    q.addBindValue(limit);
    run(q);
    while (q.next()) {
        Message m;
        m.id = toStd(q.value(1).toString());
        m.ts = q.value(2).toLongLong();
        m.project = toStd(q.value(3).toString());
        m.session = readOptionalText(q.value(4));
        m.model = readOptionalText(q.value(5));
        m.family = readOptionalText(q.value(6));
        m.tokens = {q.value(7).toLongLong(), q.value(8).toLongLong(), q.value(9).toLongLong(), q.value(10).toLongLong(),
                    q.value(11).toLongLong()};
        m.recordedAccount = readOptionalText(q.value(12));
        rows.messages.emplace_back(q.value(0).toLongLong(), std::move(m));
    }
    prepare(q, "SELECT rowid, ts, source, window, percent, resets_at, session, account FROM readings"
               " WHERE provider = ? AND rowid > ? ORDER BY rowid LIMIT ?");
    q.addBindValue(toQt(provider));
    q.addBindValue(sqlInt(after.readings));
    q.addBindValue(limit);
    run(q);
    while (q.next()) {
        Reading r;
        r.ts = q.value(1).toLongLong();
        r.source = toStd(q.value(2).toString());
        r.window = toStd(q.value(3).toString());
        r.percent = q.value(4).toDouble();
        r.resetsAt = q.value(5).toLongLong();
        r.session = toStd(q.value(6).toString());
        r.account = toStd(q.value(7).toString());
        r.provider = provider;
        rows.readings.emplace_back(q.value(0).toLongLong(), std::move(r));
    }
    return rows;
}

PushCursor SqliteStore::pushCursor(const std::string &provider) const {
    const QString prefix = "push." + toQt(provider) + ".";
    PushCursor cursor;
    // The round first: should a new one begin meanwhile, this is the old one's
    // cursor, and it won't be stored.
    cursor.round = meta(prefix + "round").toLongLong();
    cursor.messages = meta(prefix + "messages").toLongLong();
    cursor.readings = meta(prefix + "readings").toLongLong();
    return cursor;
}

bool SqliteStore::setPushCursor(const std::string &provider, const PushCursor &cursor) {
    const QString prefix = "push." + toQt(provider) + ".";
    QSqlQuery q(m_db);
    prepare(q, "INSERT OR REPLACE INTO meta(key, value) SELECT column1, column2 FROM (VALUES(?, ?), (?, ?))"
               " WHERE COALESCE((SELECT value FROM meta WHERE key = ?), '0') = ?");
    q.addBindValue(prefix + "messages");
    q.addBindValue(QString::number(cursor.messages));
    q.addBindValue(prefix + "readings");
    q.addBindValue(QString::number(cursor.readings));
    q.addBindValue(prefix + "round");
    q.addBindValue(QString::number(cursor.round));
    return q.exec() && q.numRowsAffected() > 0;
}

bool SqliteStore::pushAgain(const QString &path) {
    QSqlQuery q(m_db);
    prepare(q, "SELECT provider, MIN(rowid) FROM messages WHERE project = ? GROUP BY provider");
    q.addBindValue(path);
    if (!q.exec())
        return false;
    std::vector<std::pair<std::string, std::int64_t>> firsts;
    while (q.next())
        firsts.emplace_back(toStd(q.value(0).toString()), q.value(1).toLongLong());
    return std::all_of(firsts.begin(), firsts.end(), [this](const auto &entry) {
        PushCursor cursor = pushCursor(entry.first);
        cursor.messages = std::min(cursor.messages, entry.second - 1);
        if (!setPushCursor(entry.first, cursor))
            return false;
        QSqlQuery next(m_db);
        prepare(next, "INSERT OR REPLACE INTO meta(key, value) VALUES(?, ?)");
        next.addBindValue("push." + toQt(entry.first) + ".round");
        next.addBindValue(QString::number(cursor.round + 1));
        return next.exec();
    });
}
