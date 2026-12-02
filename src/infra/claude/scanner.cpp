#include "infra/claude/scanner.h"

#include "infra/claude/models.h"
#include "infra/claude/readings.h"
#include "qtstd.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdint>

Scanner::Scanner(const QString &projectsDir) : m_root(QDir(projectsDir).absolutePath()) {}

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

QString Scanner::projectFor(const UsageCursor &cursor, const QString &folder) {
    return cursor.projects.value(folder, decodeFolder(folder));
}

void Scanner::rememberProject(UsageCursor &cursor, const QString &folder, const QString &path, ScanBatch &batch) {
    if (cursor.projects.value(folder) == path)
        return;
    cursor.projects.insert(folder, path);
    // Rows written before the folder's real path was known used the decoded
    // folder name; the ledger moves the stored ones over, and so do the ones
    // of this batch.
    const QString provisional = decodeFolder(folder);
    batch.projects.append({folder, path, provisional});
    for (Message &m : batch.messages)
        if (m.project == toStd(provisional))
            m.project = toStd(path);
}

namespace {
std::int64_t count(const QJsonObject &o, const char *key) {
    return static_cast<std::int64_t>(o.value(QLatin1String(key)).toDouble());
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

    message.id = toStd(msg.value("id").toString());
    message.ts = QDateTime::fromString(o.value("timestamp").toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
    if (o.value("sessionId").isString())
        message.session = toStd(o.value("sessionId").toString());
    message.model = toStd(model);
    message.family = toStd(ClaudeModels::family(model, usage.value("speed").toString()));
    message.tokens = tokens;
    return message.ts > 0;
}

ScanResult Scanner::scanUnit(const QString &unit, UsageCursor &cursor, const BatchSink &sink) {
    ScanResult result;
    const QFileInfo info(unit);
    if (!info.isFile() || !info.absoluteFilePath().startsWith(m_root + "/"))
        return result;

    std::int64_t offset = cursor.positions.value(info.absoluteFilePath());
    const std::int64_t size = info.size();
    if (size < offset)  // Rewritten or truncated: read it again from the top.
        offset = 0;
    if (size == offset)
        return result;

    QFile file(info.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly) || !file.seek(offset))
        return result;

    // Restored if the batch is refused: what it learned of folders goes with it.
    const QHash<QString, QString> projectsBefore = cursor.projects;
    const QString folder = folderOf(info.absoluteFilePath());
    QString cwd = cursor.projects.contains(folder) ? QStringLiteral("known") : QString();

    ScanBatch batch;
    batch.path = info.absoluteFilePath();
    batch.size = size;
    std::int64_t position = offset;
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
            const std::int64_t ts =
                QDateTime::fromString(o.value("timestamp").toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
            batch.readings += Readings::fromLimitMessage(text, ts, o.value("sessionId").toString());
            continue;
        }
        Message m;
        const bool billable = parseLine(line, m, &cwd);
        if (!cwd.isEmpty() && cwd != "known") {
            rememberProject(cursor, folder, canonicalProject(cwd), batch);
            cwd = "known";
        }
        if (!billable)
            continue;
        m.project = toStd(projectFor(cursor, folder));
        batch.messages.append(m);
    }
    batch.offset = position;
    const int stored = sink(batch);
    if (stored < 0) {
        cursor.projects = projectsBefore;
        result.failed = true;  // not stored, so not read: the next scan starts at the same line
        return result;
    }
    result.messages = stored;
    cursor.positions.insert(batch.path, batch.offset);
    result.files = position > offset ? 1 : 0;
    result.bytes = position - offset;
    return result;
}

ScanResult Scanner::scanAll(UsageCursor &cursor, const BatchSink &sink, const ScanProgress &progress) {
    struct Pending {
        QString path;
        std::int64_t size;
    };
    const QHash<QString, std::int64_t> offsets = cursor.positions;

    // Only files that grew (or shrank) are opened, so an idle scan is one
    // stat per transcript.
    QVector<Pending> pending;
    std::int64_t total = 0;
    QDirIterator it(m_root, {"*.jsonl"}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo info(it.next());
        const std::int64_t size = info.size();
        const std::int64_t offset = offsets.value(info.absoluteFilePath(), 0);
        if (size == offset)
            continue;
        pending.append({info.absoluteFilePath(), size});
        total += size > offset ? size - offset : size;
    }

    ScanResult result;
    std::int64_t done = 0;
    for (const auto &file : pending) {
        const ScanResult one = scanUnit(file.path, cursor, sink);
        result.files += one.files;
        result.bytes += one.bytes;
        result.messages += one.messages;
        done += one.bytes;
        if (one.failed) {
            result.failed = true;
            break;
        }
        if (progress)
            progress(done, total);
    }
    return result;
}
