#include "infra/sqlite/store.h"

#include "infra/paths.h"

#include <QDir>
#include <QFileInfo>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <array>

Store::Store(const QString &path) : m_name("allot-" + QUuid::createUuid().toString(QUuid::WithoutBraces)) {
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

Store::~Store() {
    m_db.close();
    m_db = QSqlDatabase();
    if (!m_name.isEmpty() && QSqlDatabase::contains(m_name))
        QSqlDatabase::removeDatabase(m_name);
}

bool Store::migrate() {
    QSqlQuery q(m_db);
    q.exec("PRAGMA journal_mode=WAL");
    q.exec("PRAGMA synchronous=NORMAL");
    q.exec("PRAGMA user_version");
    const int version = q.next() ? q.value(0).toInt() : 0;
    if (version >= 2)
        return true;

    // files: how far each transcript has been read, so a scan only reads
    // what was appended since. projects: transcript folder -> project path.
    // messages: one row per API response (Claude Code writes a response
    // several times while it streams; the id keeps one). readings: the plan's
    // official utilization over time, which the calibration fits against.
    const std::array schema{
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
    // Version 2: readings know their session and account (the switcher
    // runs two accounts over the same transcripts), and session_accounts
    // records which account each session ran as, from when.
    const std::array accounts{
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
    if (version < 1)
        for (const char *statement : schema)
            if (!q.exec(statement)) {
                m_error = q.lastError().text();
                return false;
            }
    for (const char *statement : accounts)
        if (!q.exec(statement)) {
            m_error = q.lastError().text();
            return false;
        }
    return true;
}

QString Store::meta(const QString &key) const {
    QSqlQuery q(m_db);
    q.prepare("SELECT value FROM meta WHERE key = ?");
    q.addBindValue(key);
    return q.exec() && q.next() ? q.value(0).toString() : QString();
}

void Store::setMeta(const QString &key, const QString &value) {
    QSqlQuery q(m_db);
    q.prepare("INSERT OR REPLACE INTO meta(key, value) VALUES(?, ?)");
    q.addBindValue(key);
    q.addBindValue(value);
    q.exec();
}
