#include "infra/sqlite/hubstore.h"

#include "infra/http/tokencaps.h"
#include "infra/sqlite/store.h"
#include "qtstd.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QVariant>
#include <algorithm>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include <sys/stat.h>

namespace {
QVariant sqlInt(std::int64_t value) { return {static_cast<qlonglong>(value)}; }
QVariant optionalText(const std::optional<std::string> &text) { return text ? QVariant(toQt(*text)) : QVariant(); }
QVariant textOrNull(const std::string &text) { return text.empty() ? QVariant() : QVariant(toQt(text)); }

QString aliasesKey() { return QStringLiteral("hub.aliases"); }
QString freshForKey() { return QStringLiteral("hub.fresh_for_ms"); }
QString tokenCapsKey() { return QStringLiteral("hub.token_caps"); }
QString policyKey() { return QStringLiteral("hub.policy"); }

// Where `path` is once its directory's links are followed; empty when its
// directory isn't there. It needn't exist itself.
QString canonicalTarget(const QString &path) {
    const QFileInfo info(path);
    const QString dir = QFileInfo(info.absolutePath()).canonicalFilePath();
    return dir.isEmpty() ? QString() : dir + '/' + info.fileName();
}

bool writeMessage(QSqlQuery &q, const std::string &machine, const PushedMessage &pushed) {
    const Message &m = pushed.message;
    q.addBindValue(toQt(pushed.provider));
    q.addBindValue(toQt(m.id));
    q.addBindValue(sqlInt(m.ts));
    q.addBindValue(toQt(m.project));
    q.addBindValue(optionalText(m.session));
    q.addBindValue(optionalText(m.model));
    q.addBindValue(optionalText(m.family));
    q.addBindValue(sqlInt(m.tokens.input));
    q.addBindValue(sqlInt(m.tokens.output));
    q.addBindValue(sqlInt(m.tokens.cacheWrite5m));
    q.addBindValue(sqlInt(m.tokens.cacheWrite1h));
    q.addBindValue(sqlInt(m.tokens.cacheRead));
    q.addBindValue(textOrNull(pushed.account));
    q.addBindValue(toQt(machine));
    return q.exec();
}

// A reading's account is '' when the machine didn't know it, never NULL: it is
// part of the key, and NULLs never conflict.
bool writeReading(QSqlQuery &q, const std::string &machine, const Reading &r) {
    q.addBindValue(toQt(r.provider));
    q.addBindValue(toQt(machine));
    q.addBindValue(sqlInt(r.ts));
    q.addBindValue(toQt(r.source));
    q.addBindValue(toQt(r.window));
    q.addBindValue(r.percent);
    q.addBindValue(sqlInt(r.resetsAt));
    q.addBindValue(textOrNull(r.session));
    q.addBindValue(toQt(r.account));
    return q.exec();
}

bool writeLimit(QSqlQuery &q, const std::string &machine, const LimitEvent &l) {
    // Bound empty rather than NULL, for the key: a null QString would be NULL.
    const auto text = [](const std::string &value) { return value.empty() ? QString(QLatin1String("")) : toQt(value); };
    q.addBindValue(toQt(l.provider));
    q.addBindValue(toQt(machine));
    q.addBindValue(toQt(l.account));
    q.addBindValue(sqlInt(l.ts));
    q.addBindValue(text(l.session));
    q.addBindValue(text(l.model));
    q.addBindValue(text(l.code));
    q.addBindValue(sqlInt(l.retryAt));
    q.addBindValue(sqlInt(l.resetsAt));
    return q.exec();
}

// Corrects the responses a machine sent again: the project it now counts them
// under, and the account that wasn't known the first time. Only its own: a
// response another machine pushed (or one from before the hub knew who pushed
// what) stays as it is. The shares were worked out without either, so they
// are dropped.
bool correctResent(SqliteStore &store, const IngestBatch &batch) {
    QSqlQuery q(store.db());
    static_cast<void>(q.prepare("UPDATE messages SET project = ?, account = COALESCE(account, ?)"
                                " WHERE provider = ? AND id = ? AND machine = ?"
                                " AND (project <> ? OR (account IS NULL AND ? IS NOT NULL))"));
    std::set<std::string> corrected;
    for (const PushedMessage &pushed : batch.messages) {
        const QVariant project = toQt(pushed.message.project);
        const QVariant account = textOrNull(pushed.account);
        q.addBindValue(project);
        q.addBindValue(account);
        q.addBindValue(toQt(pushed.provider));
        q.addBindValue(toQt(pushed.message.id));
        q.addBindValue(toQt(batch.machine));
        q.addBindValue(project);
        q.addBindValue(account);
        if (!q.exec())
            return false;
        if (q.numRowsAffected() > 0)
            corrected.insert(pushed.provider);
    }
    return std::all_of(corrected.begin(), corrected.end(),
                       [&store](const std::string &provider) { return store.dropShares(toQt(provider)); });
}

// Runs `write` on each row with `q`, counting into *written the rows it
// stored anew (an existing one is left as it was); false at the first that fails.
template <typename Row, typename Write>
bool writeRows(QSqlQuery &q, const std::vector<Row> &rows, int *written, Write write) {
    return std::all_of(rows.begin(), rows.end(), [&q, written, &write](const Row &row) {
        if (!write(q, row))
            return false;
        if (q.numRowsAffected() > 0)
            ++*written;
        return true;
    });
}

// Writes every row of a batch, counting into *written the rows that were new;
// false at the first that fails.
bool writeBatch(SqliteStore &store, const IngestBatch &batch, std::int64_t at, IngestWritten *written) {
    const QSqlDatabase &db = store.db();
    // A response is taken once, from the machine that pushed it first; sent
    // again by that machine, all it can change is its project and an account
    // that wasn't known the first time.
    QSqlQuery messages(db);
    static_cast<void>(messages.prepare(
        "INSERT INTO messages(provider, id, ts, project, session, model, family, input, output, cw5m, cw1h, cr,"
        " account, machine) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT(provider, id) DO NOTHING"));
    if (!writeRows(messages, batch.messages, &written->messages,
                   [&batch](QSqlQuery &q, const PushedMessage &m) { return writeMessage(q, batch.machine, m); })
        || !correctResent(store, batch))
        return false;
    // Two accounts a machine read in the same millisecond each keep theirs.
    QSqlQuery readings(db);
    static_cast<void>(
        readings.prepare("INSERT INTO readings(provider, machine, ts, source, window, percent, resets_at, session,"
                         " account) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?)"
                         " ON CONFLICT(provider, machine, account, ts, source, window) DO NOTHING"));
    if (!writeRows(readings, batch.readings, &written->readings,
                   [&batch](QSqlQuery &q, const Reading &r) { return writeReading(q, batch.machine, r); }))
        return false;
    QSqlQuery limits(db);
    static_cast<void>(
        limits.prepare("INSERT INTO limits(provider, machine, account, ts, session, model, code, retry_at, resets_at)"
                       " VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT DO NOTHING"));
    if (!writeRows(limits, batch.limits, &written->limits,
                   [&batch](QSqlQuery &q, const LimitEvent &l) { return writeLimit(q, batch.machine, l); }))
        return false;
    QSqlQuery machine(db);
    static_cast<void>(machine.prepare("INSERT INTO machines(machine, last_push) VALUES(?, ?)"
                                      " ON CONFLICT(machine) DO UPDATE SET last_push = excluded.last_push"));
    machine.addBindValue(toQt(batch.machine));
    machine.addBindValue(sqlInt(at));
    return machine.exec();
}
}  // namespace

std::optional<IngestWritten> SqliteHub::ingest(const IngestBatch &batch, std::int64_t at) {
    QSqlQuery tx(m_store.db());
    if (!tx.exec("BEGIN IMMEDIATE"))
        return std::nullopt;
    IngestWritten written;
    if (!writeBatch(m_store, batch, at, &written)) {
        static_cast<void>(tx.exec("ROLLBACK"));
        return std::nullopt;
    }
    if (!tx.exec("COMMIT"))
        return std::nullopt;
    return written;
}

std::vector<Reading> SqliteHub::latestReadings() const {
    std::vector<Reading> rows;
    QSqlQuery q(m_store.db());
    static_cast<void>(q.prepare(
        "SELECT r.provider, r.ts, r.source, r.window, r.percent, r.resets_at, r.session, r.account FROM readings r"
        " JOIN (SELECT provider, account, window, MAX(ts) AS ts FROM readings WHERE account <> ''"
        " GROUP BY provider, window, account) l"
        " ON r.provider = l.provider AND r.account = l.account AND r.window = l.window AND r.ts = l.ts"));
    if (!q.exec())
        return rows;
    while (q.next()) {
        Reading r;
        r.provider = toStd(q.value(0).toString());
        r.ts = q.value(1).toLongLong();
        r.source = toStd(q.value(2).toString());
        r.window = toStd(q.value(3).toString());
        r.percent = q.value(4).toDouble();
        r.resetsAt = q.value(5).toLongLong();
        r.session = toStd(q.value(6).toString());
        r.account = toStd(q.value(7).toString());
        rows.push_back(std::move(r));
    }
    return rows;
}

std::vector<LimitEvent> SqliteHub::latestLimits(const std::string &provider) const {
    std::vector<LimitEvent> rows;
    QSqlQuery q(m_store.db());
    static_cast<void>(
        q.prepare("SELECT l.account, l.ts, l.retry_at, l.session, l.model, l.code, l.resets_at FROM limits l"
                  " JOIN (SELECT account, MAX(ts) AS ts FROM limits WHERE provider = ? GROUP BY account) newest"
                  " ON l.account = newest.account AND l.ts = newest.ts WHERE l.provider = ?"));
    q.addBindValue(toQt(provider));
    q.addBindValue(toQt(provider));
    if (!q.exec())
        return rows;
    while (q.next())
        rows.push_back({provider, toStd(q.value(0).toString()), q.value(1).toLongLong(), q.value(2).toLongLong(),
                        toStd(q.value(3).toString()), toStd(q.value(4).toString()), toStd(q.value(5).toString()),
                        q.value(6).toLongLong()});
    return rows;
}

std::vector<LimitEvent> SqliteHub::limits(const std::string &provider) const {
    std::vector<LimitEvent> rows;
    QSqlQuery q(m_store.db());
    static_cast<void>(q.prepare("SELECT account, ts, retry_at, session, model, code, resets_at FROM limits"
                                " WHERE provider = ? ORDER BY ts, account"));
    q.addBindValue(toQt(provider));
    if (!q.exec())
        return rows;
    // loop bound: one pass for each stored limit of the provider
    while (q.next())
        rows.push_back({provider, toStd(q.value(0).toString()), q.value(1).toLongLong(), q.value(2).toLongLong(),
                        toStd(q.value(3).toString()), toStd(q.value(4).toString()), toStd(q.value(5).toString()),
                        q.value(6).toLongLong()});
    return rows;
}

std::map<std::string, TokenCap> SqliteHub::tokenCaps(const std::string &provider) const {
    const QString text = tokenCapsText();
    if (text.isEmpty())
        return {};
    // Checked when it was imported: one that no longer reads estimates nothing.
    QString problem;
    return parseTokenCaps(text.toUtf8(), toQt(provider), &problem).value_or(std::map<std::string, TokenCap>());
}

bool SqliteHub::hasUsageOf(const LimitEvent &limit, const std::string &machine) const {
    QSqlQuery q(m_store.db());
    static_cast<void>(q.prepare("SELECT 1 FROM messages WHERE provider = ? AND account = ? AND machine = ? LIMIT 1"));
    q.addBindValue(toQt(limit.provider));
    q.addBindValue(toQt(limit.account));
    q.addBindValue(toQt(machine));
    return q.exec() && q.next();
}

std::vector<TokenUse> SqliteHub::tokenUse(const std::string &provider, std::int64_t now) const {
    std::vector<TokenUse> rows;
    QSqlQuery q(m_store.db());
    // When each account last had a response comes from the index alone; only
    // the longer window's responses are read for their tokens.
    static_cast<void>(q.prepare(
        "SELECT a.account, a.last, COALESCE(u.short, 0), COALESCE(u.long, 0) FROM"
        " (SELECT account, MAX(ts) AS last FROM messages WHERE provider = ? AND account > '' GROUP BY account) a"
        " LEFT JOIN (SELECT account, SUM(CASE WHEN ts > ? THEN input + output + cw5m + cw1h + cr ELSE 0 END) AS short,"
        " SUM(input + output + cw5m + cw1h + cr) AS long FROM messages WHERE provider = ? AND ts > ? AND ts <= ?"
        " GROUP BY account) u ON u.account = a.account"));
    q.addBindValue(toQt(provider));
    q.addBindValue(sqlInt(now - TokenWindows::Short));
    q.addBindValue(toQt(provider));
    q.addBindValue(sqlInt(now - TokenWindows::Long));
    q.addBindValue(sqlInt(now));
    if (!q.exec())
        return rows;
    while (q.next())
        rows.push_back(
            {toStd(q.value(0).toString()), q.value(2).toLongLong(), q.value(3).toLongLong(), q.value(1).toLongLong()});
    return rows;
}

std::vector<SessionAccount> SqliteHub::sessionAccounts(const std::string &provider) const {
    std::vector<SessionAccount> spans;
    QSqlQuery q(m_store.db());
    q.setForwardOnly(true);
    // Most sessions keep one account, and the index says so without reading
    // the responses: only the others' are gone through for where it changed,
    // which is each response whose account isn't the one before's.
    static_cast<void>(q.prepare(
        "WITH seen AS (SELECT IFNULL(machine, '') AS machine, session, MIN(account) AS account, MIN(ts) AS ts, '' AS id,"
        " MIN(account) <> MAX(account) AS changed FROM messages WHERE provider = ? AND session IS NOT NULL"
        " AND account IS NOT NULL GROUP BY IFNULL(machine, ''), session),"
        " walked AS (SELECT s.machine, s.session, m.account, m.ts, m.id,"
        " LAG(m.account) OVER (PARTITION BY s.machine, s.session ORDER BY m.ts, m.id) AS before"
        " FROM seen s CROSS JOIN messages m ON m.provider = ? AND IFNULL(m.machine, '') = s.machine"
        " AND m.session = s.session AND m.session IS NOT NULL AND m.account IS NOT NULL WHERE s.changed)"
        " SELECT "
        + SqliteStore::sessionSql(SqliteStore::Sessions::ByMachine)
        + " AS key, account, ts FROM (SELECT machine, session, account, ts, id FROM seen WHERE NOT changed"
          " UNION ALL SELECT machine, session, account, ts, id FROM walked WHERE before IS NULL OR before <> account)"
          " ORDER BY key, ts, id"));
    q.addBindValue(toQt(provider));
    q.addBindValue(toQt(provider));
    if (!q.exec())
        return spans;
    // loop bound: one pass for each change of account in the provider's sessions
    while (q.next())
        spans.push_back(
            {toStd(q.value(0).toString()), toStd(q.value(1).toString()), q.value(2).toLongLong(), provider});
    return spans;
}

std::vector<Message> SqliteHub::messages(const std::string &provider, std::int64_t since) const {
    return m_store.messages(provider, since, SqliteStore::Sessions::ByMachine);
}

std::vector<Message> SqliteHub::messagesOf(const std::string &provider, const std::set<std::string> &projects) const {
    return m_store.messagesOf(provider, projects, SqliteStore::Sessions::ByMachine);
}

std::vector<ProjectTotal> SqliteHub::projectTotals(const std::string &provider) const {
    return m_store.projectTotals(provider);
}

std::int64_t SqliteHub::lastMessageAt(const std::string &provider, const std::string &session) const {
    return m_store.lastMessageAt(provider, session, SqliteStore::Sessions::ByMachine);
}

std::int64_t SqliteHub::firstMessageAt(const std::string &provider) const { return m_store.firstMessageAt(provider); }

std::vector<Reading> SqliteHub::readings(const ReadingQuery &query) const {
    return m_store.readings(query, SqliteStore::Sessions::ByMachine);
}

std::optional<Reading> SqliteHub::latestReading(const Reading &series) const {
    return m_store.latestReading(series, SqliteStore::Sessions::ByMachine);
}

std::vector<SeatChange> SqliteHub::seatChanges(const std::string &provider) const {
    return m_store.seatChanges(provider);
}

std::map<std::string, std::string> SqliteHub::accountAliases() const {
    std::map<std::string, std::string> aliases;
    const std::optional<QString> stored = m_store.setting(aliasesKey());
    if (!stored)
        return aliases;
    const QJsonObject json = QJsonDocument::fromJson(stored->toUtf8()).object();
    for (auto it = json.begin(); it != json.end(); ++it)
        if (it.value().isString() && !it.value().toString().isEmpty())
            aliases.insert_or_assign(toStd(it.key()), toStd(it.value().toString()));
    return aliases;
}

bool SqliteHub::setAccountAlias(const std::string &account, const std::string &name) {
    QJsonObject json;
    for (const auto &[from, to] : accountAliases())
        json.insert(toQt(from), toQt(to));
    if (name.empty())
        json.remove(toQt(account));
    else
        json.insert(toQt(account), toQt(name));
    if (!m_store.setSetting(aliasesKey(), QString::fromUtf8(QJsonDocument(json).toJson(QJsonDocument::Compact))))
        return false;
    // Shares never fall, so ones worked out while an account's usage counted
    // under another name would stay: the next report works them out again.
    QSqlQuery providers(m_store.db());
    if (!providers.exec("SELECT DISTINCT provider FROM messages"))
        return false;
    std::vector<std::string> ids;
    while (providers.next())
        ids.push_back(toStd(providers.value(0).toString()));
    return std::all_of(ids.begin(), ids.end(), [this](const std::string &id) { return m_store.clearShares(id); });
}

std::int64_t SqliteHub::freshFor() const {
    const std::optional<QString> stored = m_store.setting(freshForKey());
    return stored ? std::max<qlonglong>(0, stored->toLongLong()) : 0;
}

bool SqliteHub::setFreshFor(std::int64_t ms) {
    return m_store.setSetting(freshForKey(), QString::number(std::max<std::int64_t>(0, ms)));
}

QString SqliteHub::policy() const { return m_store.setting(policyKey()).value_or(QString()); }

bool SqliteHub::setPolicy(const QString &text) { return m_store.setSetting(policyKey(), text); }

QString SqliteHub::tokenCapsText() const { return m_store.setting(tokenCapsKey()).value_or(QString()); }

bool SqliteHub::setTokenCaps(const QString &text) { return m_store.setSetting(tokenCapsKey(), text); }

std::map<std::string, std::int64_t> SqliteHub::machines() const {
    std::map<std::string, std::int64_t> seen;
    QSqlQuery q(m_store.db());
    if (!q.exec("SELECT machine, last_push FROM machines"))
        return seen;
    while (q.next())
        seen.insert_or_assign(toStd(q.value(0).toString()), q.value(1).toLongLong());
    return seen;
}

SqliteHub::SqliteHub(SqliteStore &store)
    : m_store(store), m_path(QFileInfo(store.db().databaseName()).absoluteFilePath()), m_file(fileId(m_path)) {}

std::optional<SqliteHub::FileId> SqliteHub::fileId(const QString &path) {
    struct stat info{};
    if (::stat(QFile::encodeName(path).constData(), &info) != 0)
        return std::nullopt;
    return FileId{static_cast<std::uint64_t>(info.st_dev), static_cast<std::uint64_t>(info.st_ino)};
}

bool SqliteHub::isDatabase(const QString &file) const {
    const std::optional<FileId> id = fileId(file);
    const QString target = canonicalTarget(file);
    // SQLite resolves symlinks on the database path before opening sidecars, so
    // a hub opened via a link keeps its -wal/-shm/-journal beside the target.
    const QString resolved = QFileInfo(m_path).canonicalFilePath();
    const QString base = resolved.isEmpty() ? m_path : resolved;
    static const std::vector<const char *> suffixes{"", "-wal", "-shm", "-journal"};
    if (!target.isEmpty() && target == canonicalTarget(m_path))
        return true;
    return std::any_of(suffixes.cbegin(), suffixes.cend(), [&](const char *suffix) {
        const QString path = base + suffix;
        return (id && id == fileId(path)) || (!target.isEmpty() && target == canonicalTarget(path));
    });
}

bool SqliteHub::usable() const {
    // The file it opened is still at its path: a deleted file, or a volume
    // gone from under it, would otherwise go on answering from the open handle.
    if (m_file && fileId(m_path) != m_file)
        return false;
    // One read of each table the hub can't work without; each reads no more
    // than its first row.
    QSqlQuery q(m_store.db());
    return q.exec("SELECT EXISTS(SELECT 1 FROM messages), EXISTS(SELECT 1 FROM readings),"
                  " EXISTS(SELECT 1 FROM hub_keys), EXISTS(SELECT 1 FROM settings),"
                  " EXISTS(SELECT 1 FROM machines), EXISTS(SELECT 1 FROM limits)")
           && q.next();
}

Outcome SqliteHub::backup(const QString &file) const {
    if (isDatabase(file)) {
        return Outcome::failure(
            toStd(QStringLiteral("%1 is the hub's database (or a file SQLite keeps beside it); back up to another file")
                      .arg(file)));
    }
    // Made in a directory of its own beside `file` (on the same file system,
    // so it can be renamed over it), which only this user can get into.
    const QString dir = QFileInfo(file).absolutePath();
    const QTemporaryDir scratch(dir + "/.allot-backup-XXXXXX");
    if (!scratch.isValid())
        return Outcome::failure(
            toStd(QStringLiteral("Can't make a directory in %1: %2").arg(dir, scratch.errorString())));
    const QString partial = scratch.filePath("hub.db");
    QSqlQuery q(m_store.db());
    static_cast<void>(q.prepare("VACUUM INTO ?"));
    q.addBindValue(partial);
    if (!q.exec()) {
        return Outcome::failure(
            toStd(QStringLiteral("Can't copy the database to %1: %2").arg(file, q.lastError().text())));
    }
    // VACUUM INTO creates the copy with the umask's mode, so restrict it to
    // the owner before it replaces the destination.
    if (!QFile::setPermissions(partial, QFileDevice::ReadOwner | QFileDevice::WriteOwner))
        return Outcome::failure(toStd(QStringLiteral("Can't restrict the copy at %1").arg(partial)));
    // QFile::rename won't replace a file; rename(2) does, in one step.
    if (std::rename(QFile::encodeName(partial).constData(), QFile::encodeName(file).constData()) != 0)
        return Outcome::failure(toStd(QStringLiteral("Can't move the copy to %1").arg(file)));
    return {};
}

bool SqliteHub::addKey(const QString &name, const QString &hash, std::int64_t at) {
    QSqlQuery q(m_store.db());
    static_cast<void>(q.prepare("INSERT INTO hub_keys(name, hash, created) VALUES(?, ?, ?)"));
    q.addBindValue(name);
    q.addBindValue(hash);
    q.addBindValue(sqlInt(at));
    return q.exec();
}

bool SqliteHub::revokeKey(const QString &name, std::int64_t at) {
    QSqlQuery q(m_store.db());
    static_cast<void>(q.prepare("UPDATE hub_keys SET revoked = ? WHERE name = ? AND revoked IS NULL"));
    q.addBindValue(sqlInt(at));
    q.addBindValue(name);
    return q.exec() && q.numRowsAffected() > 0;
}

std::vector<SqliteHub::Key> SqliteHub::keys() const {
    std::vector<Key> all;
    QSqlQuery q(m_store.db());
    if (!q.exec("SELECT name, created, revoked FROM hub_keys ORDER BY name"))
        return all;
    while (q.next())
        all.push_back({q.value(0).toString(), q.value(1).toLongLong(), q.value(2).toLongLong()});
    return all;
}

std::optional<QString> SqliteHub::keyNamed(const QString &hash) const {
    QSqlQuery q(m_store.db());
    static_cast<void>(q.prepare("SELECT name FROM hub_keys WHERE hash = ? AND revoked IS NULL"));
    q.addBindValue(hash);
    if (!q.exec() || !q.next())
        return std::nullopt;
    return q.value(0).toString();
}
