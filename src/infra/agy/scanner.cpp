#include "infra/agy/scanner.h"

#include "infra/agy/models.h"
#include "qtstd.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVector>
#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>

namespace {
constexpr const char *TranscriptTail = "/.system_generated/logs/transcript.jsonl";

std::string tailKey(const std::string &path) { return path + "#tail"; }

std::int64_t count(const QJsonObject &o, const char *key) {
    return static_cast<std::int64_t>(o.value(QLatin1String(key)).toDouble());
}

// The line (without its newline) that ends at offset, when the byte before
// offset is a newline; nullopt when it is not, or the file cannot be read.
std::optional<QByteArray> lineEndingAt(QFile &file, std::int64_t offset) {
    constexpr qint64 Chunk = qint64{64} * 1024;
    QByteArray text;
    qint64 from = offset;
    while (from > 0) {
        const qint64 start = std::max<qint64>(0, from - Chunk);
        if (!file.seek(start))
            return std::nullopt;
        const QByteArray piece = file.read(from - start);
        if (piece.size() != from - start)
            return std::nullopt;
        text.prepend(piece);
        from = start;
        // The newline that ends the line is the last byte; the one before it
        // (if any) ends the line before.
        if (!text.endsWith('\n'))
            return std::nullopt;
        const qsizetype before = text.lastIndexOf('\n', text.size() - 2);
        if (before >= 0)
            return text.mid(before + 1, text.size() - before - 2);
    }
    if (text.isEmpty() || !text.endsWith('\n'))
        return std::nullopt;
    return text.chopped(1);
}
}

AgyScanner::AgyScanner(const QString &brainDir, QString summariesPath)
    : m_root(QDir(brainDir).absolutePath()), m_summariesPath(std::move(summariesPath)) {}

std::int64_t AgyScanner::checksum(const QByteArray &line) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const char c : line) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ULL;
    }
    return static_cast<std::int64_t>(hash >> 1U);
}

QString AgyScanner::conversationOf(const QString &path) const {
    return QDir(m_root).relativeFilePath(path).section('/', 0, 0);
}

std::int64_t AgyScanner::resumeOffset(const QString &path, std::int64_t size, const UsageCursor &cursor) {
    const auto read = cursor.positions.find(toStd(path));
    const std::int64_t offset = read != cursor.positions.end() ? read->second : 0;
    if (offset <= 0 || size < offset)  // shrunk: rewritten
        return 0;
    const auto tail = cursor.positions.find(tailKey(toStd(path)));
    if (tail == cursor.positions.end())
        return 0;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    const std::optional<QByteArray> last = lineEndingAt(file, offset);
    return last && checksum(*last) == tail->second ? offset : 0;
}

bool AgyScanner::parseLine(const QByteArray &line, const QString &conversation, QString &model, Message &message) {
    // Most steps cost nothing and name nothing: skip them before a JSON parse.
    if (!line.contains("_tokens\"") && !line.contains("\"model\""))
        return false;
    const QJsonObject o = QJsonDocument::fromJson(line).object();
    const QString named = o.value("model").toString();
    if (!named.isEmpty())
        model = named;
    Tokens tokens;
    tokens.input = count(o, "input_tokens");
    tokens.output = count(o, "output_tokens");
    tokens.cacheRead = count(o, "cache_read_tokens");
    if (tokens.total() <= 0 || tokens.input < 0 || tokens.output < 0 || tokens.cacheRead < 0)
        return false;
    // A step still running may be written again when it is done.
    const QString status = o.value("status").toString();
    if ((!status.isEmpty() && status != "DONE") || !o.value("step_index").isDouble())
        return false;
    const std::int64_t ts =
        QDateTime::fromString(o.value("created_at").toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
    if (ts <= 0 || conversation.isEmpty())
        return false;
    message.id = toStd(conversation) + ":" + std::to_string(count(o, "step_index"));
    message.ts = ts;
    message.session = toStd(conversation);
    message.family = toStd(AgyModels::family(model.isEmpty() ? QStringLiteral("unknown") : model));
    if (!model.isEmpty())
        message.model = toStd(model);
    message.tokens = tokens;
    return true;
}

QString AgyScanner::projectOf(const QString &conversation) {
    if (!m_summaries)
        m_summaries = std::make_unique<AgySummaries>(m_summariesPath);
    return m_summaries->projectOf(conversation);
}

int AgyScanner::link(const QString &path, const QString &conversation, UsageCursor &cursor, const BatchSink &sink) {
    const QString found = projectOf(conversation);
    if (found.isEmpty())
        return 0;
    const std::string folder = toStd(conversation);
    ScanBatch batch;
    batch.path = toStd(path);
    batch.size = QFileInfo(path).size();
    batch.offset = cursor.positions[batch.path];
    batch.projects.push_back({folder, toStd(found), "agy:" + folder});
    const int written = sink(batch);
    if (written >= 0)
        cursor.projects.insert_or_assign(folder, toStd(found));
    return written;
}

ScanResult AgyScanner::scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) {
    const ScanResult result = scanFile(unit, cursor, sink);
    m_summaries.reset();
    return result;
}

ScanResult AgyScanner::scanFile(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) {
    ScanResult result;
    const QFileInfo info(toQt(unit));
    const QString path = info.absoluteFilePath();
    if (!info.isFile() || !path.startsWith(m_root + "/"))
        return result;
    const std::int64_t size = info.size();
    const std::int64_t offset = resumeOffset(path, size, cursor);
    if (size == offset && (size == 0 || cursor.positions.count(tailKey(toStd(path))) > 0))
        return result;

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || !file.seek(offset))
        return result;
    const QString conversation = conversationOf(path);
    const std::string folder = toStd(conversation);
    const std::string provisional = "agy:" + folder;

    ScanBatch batch;
    batch.path = toStd(path);
    batch.size = size;
    QString model;
    std::int64_t position = offset;
    QByteArray last;
    while (!file.atEnd()) {
        const QByteArray line = file.readLine();
        // A line still being written has no newline yet; leave it for the next scan.
        if (!line.endsWith('\n'))
            break;
        position += line.size();
        last = line.chopped(1);
        Message m;
        if (parseLine(line, conversation, model, m))
            batch.messages.push_back(std::move(m));
    }
    batch.offset = position;

    // The project: what the cursor knows, else what the summaries say now. A
    // conversation whose row isn't there yet is charged to a stand-in that the
    // link replaces when it is.
    const auto known = cursor.projects.find(folder);
    std::string project = known != cursor.projects.end() ? known->second : std::string();
    std::optional<std::map<std::string, std::string>> projectsBefore;
    if (project.empty()) {
        const QString found = projectOf(conversation);
        if (!found.isEmpty()) {
            project = toStd(found);
            projectsBefore = cursor.projects;
            cursor.projects.insert_or_assign(folder, project);
            batch.projects.push_back({folder, project, provisional});
        }
    }
    for (Message &m : batch.messages)
        m.project = project.empty() ? provisional : project;

    const int written = sink(batch);
    if (written < 0) {
        if (projectsBefore)
            cursor.projects = std::move(*projectsBefore);
        result.failed = true;  // not stored, so not read: the next scan starts at the same line
        return result;
    }
    result.messages = written;
    cursor.positions.insert_or_assign(batch.path, batch.offset);
    if (position > offset) {
        // The checksum is stored after the offset: a failure between them
        // leaves a stale one, which only makes the next scan read from the top.
        ScanBatch tail;
        tail.path = tailKey(batch.path);
        tail.offset = checksum(last);
        if (sink(tail) >= 0)
            cursor.positions.insert_or_assign(tail.path, tail.offset);
    }
    result.files = position > offset ? 1 : 0;
    result.bytes = position - offset;
    return result;
}

ScanResult AgyScanner::scanAll(UsageCursor &cursor, const BatchSink &sink, const ScanProgress &progress) {
    struct Pending {
        QString path;
        std::int64_t work = 0;
    };
    QVector<Pending> pending;
    std::int64_t total = 0;
    ScanResult result;
    const QDir root(m_root);
    const QStringList conversations = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &conversation : conversations) {
        const QFileInfo info(m_root + "/" + conversation + TranscriptTail);
        if (!info.isFile())
            continue;
        const std::int64_t size = info.size();
        const std::int64_t offset = resumeOffset(info.absoluteFilePath(), size, cursor);
        if (size == offset && (size == 0 || cursor.positions.count(tailKey(toStd(info.absoluteFilePath()))) > 0)) {
            // Nothing new, but the conversation may have been read before its
            // summary existed: link it now, which moves its stand-in rows.
            if (size > 0 && cursor.projects.count(toStd(conversation)) == 0)
                result.failed = link(info.absoluteFilePath(), conversation, cursor, sink) < 0 || result.failed;
            continue;
        }
        pending.append({info.absoluteFilePath(), size - offset});
        total += size - offset;
    }
    std::int64_t done = 0;
    for (const Pending &file : std::as_const(pending)) {
        const ScanResult one = scanFile(toStd(file.path), cursor, sink);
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
    m_summaries.reset();
    return result;
}
