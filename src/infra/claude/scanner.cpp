#include "infra/claude/scanner.h"

#include "infra/claude/readings.h"
#include "infra/sqlite/store.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlQuery>

Scanner::Scanner(SqliteStore &store, const QString &projectsDir)
    : m_store(store), m_root(QDir(projectsDir).absolutePath()) {
    QSqlQuery q(m_store.db());
    q.exec("SELECT key, path FROM projects");
    while (q.next())
        m_projects.insert(q.value(0).toString(), q.value(1).toString());
}

QString Scanner::canonicalProject(const QString &cwd) {
    QString path = QDir::cleanPath(cwd);
    const qsizetype worktree = path.indexOf("/.claude/worktrees/");
    if (worktree > 0)
        path = path.left(worktree);
    return path;
}

QString Scanner::decodeFolder(const QString &folder) {
    QString path = folder;
    path.replace('-', '/');
    return path.startsWith('/') ? path : "/" + path;
}

QString Scanner::folderOf(const QString &path) const { return QDir(m_root).relativeFilePath(path).section('/', 0, 0); }

QString Scanner::projectFor(const QString &folder) const { return m_projects.value(folder, decodeFolder(folder)); }

void Scanner::rememberProject(const QString &folder, const QString &path) {
    if (m_projects.value(folder) == path)
        return;
    m_projects.insert(folder, path);
    QSqlQuery q(m_store.db());
    q.prepare("INSERT OR REPLACE INTO projects(key, path) VALUES(?, ?)");
    q.addBindValue(folder);
    q.addBindValue(path);
    q.exec();
    // Rows written before the folder's real path was known used the decoded
    // folder name; move them over.
    q.prepare("UPDATE messages SET project = ? WHERE project = ?");
    q.addBindValue(path);
    q.addBindValue(decodeFolder(folder));
    q.exec();
}

namespace {
qint64 count(const QJsonObject &o, const char *key) {
    return static_cast<qint64>(o.value(QLatin1String(key)).toDouble());
}

Tokens tokensOf(const QJsonObject &usage) {
    Tokens t;
    t.input = count(usage, "input_tokens");
    t.output = count(usage, "output_tokens");
    t.cacheRead = count(usage, "cache_read_input_tokens");
    const QJsonObject creation = usage.value("cache_creation").toObject();
    if (creation.isEmpty()) {
        t.cacheWrite5m = count(usage, "cache_creation_input_tokens");
    } else {
        t.cacheWrite5m = count(creation, "ephemeral_5m_input_tokens");
        t.cacheWrite1h = count(creation, "ephemeral_1h_input_tokens");
    }
    return t;
}
}

bool Scanner::parseLine(const QByteArray &line, Message &message, QString *cwd) {
    // Most lines are user turns, tool results, and file snapshots; skip them
    // before paying for a JSON parse. Only cwd-bearing lines are parsed when
    // the caller still needs the folder's project path.
    const bool assistant = line.contains("\"assistant\"") && line.contains("\"usage\"");
    if (!assistant && !(cwd && cwd->isEmpty() && line.contains("\"cwd\"")))
        return false;

    const QJsonObject o = QJsonDocument::fromJson(line).object();
    if (cwd && cwd->isEmpty())
        *cwd = o.value("cwd").toString();
    if (!assistant || o.value("type").toString() != "assistant")
        return false;

    const QJsonObject msg = o.value("message").toObject();
    const QString model = msg.value("model").toString();
    const QJsonObject usage = msg.value("usage").toObject();
    if (msg.value("id").toString().isEmpty() || usage.isEmpty() || model.isEmpty() || model.startsWith('<'))
        return false;

    // Agentic turns report each underlying API call in iterations[] and may
    // leave the top-level counts at zero, so the iterations win when present.
    Tokens tokens;
    const QJsonArray iterations = usage.value("iterations").toArray();
    for (const auto &iteration : iterations)
        tokens += tokensOf(iteration.toObject());
    if (tokens.total() == 0)
        tokens = tokensOf(usage);
    if (tokens.total() == 0)
        return false;

    message.id = msg.value("id").toString();
    message.ts = QDateTime::fromString(o.value("timestamp").toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
    message.session = o.value("sessionId").toString();
    message.model = model;
    message.family = modelFamily(model, usage.value("speed").toString());
    message.tokens = tokens;
    return message.ts > 0;
}

ScanResult Scanner::scanFile(const QString &path) {
    ScanResult result;
    const QFileInfo info(path);
    if (!info.isFile() || !info.absoluteFilePath().startsWith(m_root + "/"))
        return result;

    QSqlQuery q(m_store.db());
    q.prepare("SELECT size, offset FROM files WHERE path = ?");
    q.addBindValue(info.absoluteFilePath());
    qint64 offset = 0;
    if (q.exec() && q.next())
        offset = q.value(1).toLongLong();
    const qint64 size = info.size();
    if (size < offset)  // Rewritten or truncated: read it again from the top.
        offset = 0;
    if (size == offset)
        return result;

    QFile file(info.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly) || !file.seek(offset))
        return result;

    const QString folder = folderOf(info.absoluteFilePath());
    QString cwd = m_projects.contains(folder) ? QStringLiteral("known") : QString();

    m_store.db().transaction();
    QSqlQuery insert(m_store.db());
    insert.prepare(
        "INSERT OR REPLACE INTO messages(id, ts, project, session, model, family, input, output, cw5m, cw1h, cr)"
        " VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
    qint64 position = offset;
    while (!file.atEnd()) {
        const QByteArray line = file.readLine();
        // A line still being written has no newline yet; leave it for the
        // next scan.
        if (!line.endsWith('\n'))
            break;
        position += line.size();
        // Claude Code writes "You've hit your weekly limit · resets ..." when
        // a limit stops a session: an exact 100% reading of that window.
        if (line.contains("hit your") && line.contains("<synthetic>")) {
            const QJsonObject o = QJsonDocument::fromJson(line).object();
            const QString text =
                o.value("message").toObject().value("content").toArray().first().toObject().value("text").toString();
            const qint64 ts =
                QDateTime::fromString(o.value("timestamp").toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
            for (const Reading &reading : Readings::fromLimitMessage(text, ts, o.value("sessionId").toString()))
                m_store.insertReading(reading);
            continue;
        }
        Message m;
        const bool billable = parseLine(line, m, &cwd);
        if (!cwd.isEmpty() && cwd != "known") {
            rememberProject(folder, canonicalProject(cwd));
            cwd = "known";
        }
        if (!billable)
            continue;
        insert.addBindValue(m.id);
        insert.addBindValue(m.ts);
        insert.addBindValue(projectFor(folder));
        insert.addBindValue(m.session);
        insert.addBindValue(m.model);
        insert.addBindValue(m.family);
        insert.addBindValue(m.tokens.input);
        insert.addBindValue(m.tokens.output);
        insert.addBindValue(m.tokens.cacheWrite5m);
        insert.addBindValue(m.tokens.cacheWrite1h);
        insert.addBindValue(m.tokens.cacheRead);
        if (insert.exec())
            ++result.messages;
    }
    QSqlQuery done(m_store.db());
    done.prepare("INSERT OR REPLACE INTO files(path, size, offset) VALUES(?, ?, ?)");
    done.addBindValue(info.absoluteFilePath());
    done.addBindValue(size);
    done.addBindValue(position);
    done.exec();
    m_store.db().commit();

    result.files = position > offset ? 1 : 0;
    result.bytes = position - offset;
    return result;
}

ScanResult Scanner::scanAll(const Progress &progress) {
    struct Pending {
        QString path;
        qint64 size;
    };
    QHash<QString, qint64> offsets;
    QSqlQuery q(m_store.db());
    q.exec("SELECT path, offset FROM files");
    while (q.next())
        offsets.insert(q.value(0).toString(), q.value(1).toLongLong());

    // Only files that grew (or shrank) are opened, so an idle scan is one
    // stat per transcript.
    QVector<Pending> pending;
    qint64 total = 0;
    QDirIterator it(m_root, {"*.jsonl"}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo info(it.next());
        const qint64 size = info.size();
        const qint64 offset = offsets.value(info.absoluteFilePath(), 0);
        if (size == offset)
            continue;
        pending.append({info.absoluteFilePath(), size});
        total += size > offset ? size - offset : size;
    }

    ScanResult result;
    qint64 done = 0;
    for (const auto &file : pending) {
        const ScanResult one = scanFile(file.path);
        result.files += one.files;
        result.bytes += one.bytes;
        result.messages += one.messages;
        done += one.bytes;
        if (progress)
            progress(done, total);
    }
    return result;
}
