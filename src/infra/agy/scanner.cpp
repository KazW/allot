#include "infra/agy/scanner.h"

#include "infra/agy/models.h"
#include "qtstd.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVector>
#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace {
constexpr const char *TranscriptTail = "/.system_generated/logs/transcript.jsonl";
constexpr qint64 Chunk = qint64{64} * 1024;
// A line longer than this is skipped, whole, and stands in the cursor as a marker.
constexpr qint64 MaxLine = qint64{4} * 1024 * 1024;
// A scan stores what it has read in batches of at most this many responses.
constexpr std::size_t BatchMessages = 500;
// How long a transcript may stay unchanged before a missing parent summary is given up on.
constexpr qint64 GiveUpOnParent = qint64{3600} * 1000;
// How far back a resumed scan looks for the model the lines it reads inherit.
constexpr qint64 ModelLookback = qint64{1} * 1024 * 1024;
QByteArray oversizeLine() { return {"#oversize"}; }

std::string tailKey(const std::string &path) { return path + "#tail"; }

std::int64_t count(const QJsonObject &o, const char *key) {
    return static_cast<std::int64_t>(o.value(QLatin1String(key)).toDouble());
}

// The line (without its newline) that ends at offset, when the byte before
// offset is a newline; nullopt when it is not, or the file cannot be read. A
// line longer than MaxLine reads as the marker the forward scan stored for it.
std::optional<QByteArray> lineEndingAt(QFile &file, std::int64_t offset) {
    if (offset <= 0 || !file.seek(offset - 1) || file.read(1) != "\n")
        return std::nullopt;
    QByteArray line;  // built back to front
    qint64 end = offset - 1;
    while (end > 0) {
        if (line.size() > MaxLine)
            return oversizeLine();
        const qint64 start = std::max<qint64>(0, end - Chunk);
        if (!file.seek(start))
            return std::nullopt;
        const QByteArray piece = file.read(end - start);
        if (piece.size() != end - start)
            return std::nullopt;
        const qsizetype newline = piece.lastIndexOf('\n');
        if (newline >= 0) {
            line.prepend(piece.mid(newline + 1));
            break;
        }
        line.prepend(piece);
        end = start;
    }
    return line.size() > MaxLine ? oversizeLine() : line;
}

// The model the last line before offset that names one names, looking back a
// bounded way: what the lines after it inherit, as in a single pass.
QString modelBefore(QFile &file, std::int64_t offset) {
    const qint64 start = std::max<qint64>(0, offset - ModelLookback);
    if (!file.seek(start))
        return {};
    const QByteArray text = file.read(offset - start);
    qsizetype end = text.size();
    while (end > 0) {
        const qsizetype newline = end > 1 ? text.lastIndexOf('\n', end - 2) : -1;
        const qsizetype from = newline + 1;
        // A line cut by the lookback's start is not whole.
        if (from == 0 && start > 0)
            break;
        const QByteArray line = text.mid(from, end - from);
        if (line.contains("\"model\"")) {
            const QString model = QJsonDocument::fromJson(line).object().value("model").toString();
            if (!model.isEmpty())
                return model;
        }
        end = from;
    }
    return {};
}

enum class Line : std::uint8_t { Complete, Oversize, Partial, End };

// The next line, at most MaxLine of it kept: a longer one is read through to
// its newline and dropped. One that has no newline yet (still being
// written) is Partial.
Line nextLine(QFile &file, QByteArray &line) {
    if (file.atEnd())
        return Line::End;
    line = file.readLine(MaxLine + 1);
    if (line.endsWith('\n'))
        return Line::Complete;
    if (line.size() < MaxLine - 1)
        return Line::Partial;
    QByteArray rest = file.readLine(Chunk);
    while (!rest.isEmpty() && !rest.endsWith('\n'))
        rest = file.readLine(Chunk);
    return rest.endsWith('\n') ? Line::Oversize : Line::Partial;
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

QString AgyScanner::projectOf(const QString &conversation, const QString &transcript) {
    if (!m_summaries)
        m_summaries = std::make_unique<AgySummaries>(m_summariesPath);
    const AgySummaries::Project found = m_summaries->projectOf(conversation);
    // A broken chain is retried until the transcript has been quiet for a
    // while, then its own workspace stands.
    const bool quiet = QFileInfo(transcript).lastModified().msecsTo(QDateTime::currentDateTime()) > GiveUpOnParent;
    return found.settled || quiet ? found.path : QString();
}

int AgyScanner::link(const QString &path, const QString &conversation, UsageCursor &cursor, const BatchSink &sink) {
    const QString found = projectOf(conversation, path);
    if (found.isEmpty())
        return 0;
    const std::string folder = toStd(conversation);
    ScanBatch batch;
    batch.path = toStd(path);
    batch.size = QFileInfo(path).size();
    batch.offset = cursor.positions[batch.path];
    batch.projects.push_back({folder, toStd(found), "agy:" + folder});
    // The rows it moves were counted under the stand-in, and so were the shares held from them.
    batch.reattributed = true;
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

ScanBatch AgyScanner::readBatch(QFile &file, const QString &conversation, Position &at) {
    ScanBatch batch;
    batch.path = toStd(file.fileName());
    batch.size = file.size();
    while (batch.messages.size() < BatchMessages) {
        QByteArray line;
        const Line kind = nextLine(file, line);
        if (kind == Line::End || kind == Line::Partial)
            break;  // a partial line waits for its newline
        at.offset = file.pos();
        at.last = kind == Line::Oversize ? oversizeLine() : line.chopped(1);
        Message m;
        if (kind == Line::Complete && parseLine(line, conversation, at.model, m))
            batch.messages.push_back(std::move(m));
    }
    // Whatever was read past the last whole line is read again, whole, next time.
    static_cast<void>(file.seek(at.offset));
    batch.offset = at.offset;
    return batch;
}

bool AgyScanner::store(const ScanBatch &batch, const QByteArray &last, UsageCursor &cursor, const BatchSink &sink,
                       ScanResult &result) {
    const int written = sink(batch);
    if (written < 0)
        return false;  // not stored, so not read: the next scan starts at the same line
    result.messages += written;
    cursor.positions.insert_or_assign(batch.path, batch.offset);
    // The checksum is stored after the offset: a failure between them leaves a
    // stale one, which only makes the next scan read from the top.
    ScanBatch tail;
    tail.path = tailKey(batch.path);
    tail.offset = checksum(last);
    if (sink(tail) >= 0)
        cursor.positions.insert_or_assign(tail.path, tail.offset);
    return true;
}

// Charges a batch's responses to the conversation's project: what the cursor
// knows, else what the summaries say now (asked once per scan). A conversation
// whose row isn't there yet is charged to a stand-in that the link replaces
// when it is. Returns the cursor's projects as they were when this batch
// added a link, to put back if the batch is refused.
std::optional<std::map<std::string, std::string>> AgyScanner::attribute(ScanBatch &batch, const QString &conversation,
                                                                        Charge &charge, UsageCursor &cursor) {
    const std::string folder = toStd(conversation);
    std::optional<std::map<std::string, std::string>> before;
    if (!charge.asked) {
        charge.asked = true;
        const QString found = projectOf(conversation, QString::fromStdString(batch.path));
        if (!found.isEmpty()) {
            charge.project = toStd(found);
            before = cursor.projects;
            cursor.projects.insert_or_assign(folder, charge.project);
            batch.projects.push_back({folder, charge.project, "agy:" + folder});
            // Earlier responses were stored under the stand-in, and shares held from them.
            batch.reattributed = charge.earlier;
        }
    }
    for (Message &m : batch.messages)
        m.project = charge.project.empty() ? "agy:" + folder : charge.project;
    return before;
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
    if (!file.open(QIODevice::ReadOnly))
        return result;
    // The lines after the offset inherit the model the lines before it named.
    Position at{offset, {}, offset > 0 ? modelBefore(file, offset) : QString()};
    if (!file.seek(offset))
        return result;

    const QString conversation = conversationOf(path);
    const auto known = cursor.projects.find(toStd(conversation));
    Charge charge{known != cursor.projects.end() ? known->second : std::string(), known != cursor.projects.end(),
                  offset > 0};
    std::int64_t consumed = offset;
    while (true) {
        ScanBatch batch = readBatch(file, conversation, at);
        if (batch.offset == consumed)
            break;  // nothing consumed
        const std::optional<std::map<std::string, std::string>> projectsBefore =
            attribute(batch, conversation, charge, cursor);
        if (!store(batch, at.last, cursor, sink, result)) {
            if (projectsBefore)
                cursor.projects = *projectsBefore;
            result.failed = true;
            return result;
        }
        result.bytes += batch.offset - consumed;
        result.files = 1;
        consumed = batch.offset;
    }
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
    QDirIterator conversations(m_root, QDir::Dirs | QDir::NoDotAndDotDot);
    while (conversations.hasNext()) {
        const QFileInfo info(conversations.next() + TranscriptTail);
        if (!info.isFile())
            continue;
        const QString path = info.absoluteFilePath();
        const std::int64_t size = info.size();
        const std::int64_t offset = resumeOffset(path, size, cursor);
        if (size == offset && (size == 0 || cursor.positions.count(tailKey(toStd(path))) > 0)) {
            // Nothing new, but the conversation may have been read before its
            // summary existed: link it now, which moves its stand-in rows.
            const QString conversation = conversationOf(path);
            if (size > 0 && cursor.projects.count(toStd(conversation)) == 0)
                result.failed = link(path, conversation, cursor, sink) < 0 || result.failed;
            continue;
        }
        pending.append({path, size - offset});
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
