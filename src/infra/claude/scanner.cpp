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
#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <numeric>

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

QString Scanner::folderKey(const QString &directory) {
    QString key = directory;
    for (QChar &c : key) {
        const char16_t u = c.unicode();
        const bool alnum = (u >= u'a' && u <= u'z') || (u >= u'A' && u <= u'Z') || (u >= u'0' && u <= u'9');
        if (!alnum)
            c = QLatin1Char('-');
    }
    return key;
}

bool Scanner::pathFitsFolder(const QString &path, const QString &folder) {
    const QString key = folderKey(path);
    return key == folder || folder.startsWith(key + "--claude-worktrees-");
}

QString Scanner::folderPrefix(const QString &folder) const { return m_root + "/" + folder + "/"; }

QString Scanner::folderOf(const QString &path) const { return QDir(m_root).relativeFilePath(path).section('/', 0, 0); }

QString Scanner::projectFor(const UsageCursor &cursor, const QString &folder) {
    const auto known = cursor.projects.find(toStd(folder));
    return known != cursor.projects.end() ? toQt(known->second) : decodeFolder(folder);
}

void Scanner::rememberProject(UsageCursor &cursor, const QString &folder, const QString &path, ScanBatch &batch) {
    const auto known = cursor.projects.find(toStd(folder));
    if ((known != cursor.projects.end() ? toQt(known->second) : QString()) == path)
        return;
    cursor.projects.insert_or_assign(toStd(folder), toStd(path));
    // Rows written before the folder's real path was known used the decoded
    // folder name; the ledger moves the stored ones over, and so do the ones
    // of this batch.
    const QString provisional = decodeFolder(folder);
    const ProjectLink link{toStd(folder), toStd(path), toStd(provisional)};
    if (m_withhold == link.folder)
        m_deferred.insert_or_assign(link.folder, link);
    else
        batch.projects.push_back(link);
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
    const QJsonArray iterations = usage.value("iterations").toArray();
    Tokens tokens =
        std::accumulate(iterations.begin(), iterations.end(), Tokens{}, [](Tokens sum, const QJsonValue &iteration) {
            sum += tokensOf(iteration.toObject());
            return sum;
        });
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

ScanResult Scanner::scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) {
    // A folder whose stored path is wrong is repaired by a full scan, which
    // reads all of its files; one file alone would fix the path and strand
    // the rest.
    const QString folder = folderOf(toQt(unit));
    const auto known = cursor.projects.find(toStd(folder));
    if (known != cursor.projects.end() && !pathFitsFolder(toQt(known->second), folder))
        return {};
    return scanFile(unit, cursor, sink);
}

namespace {

// Claude Code writes "You've hit your weekly limit · resets ..." when a limit
// stops a session: an exact 100% reading of that window.
std::vector<Reading> limitHitReadings(const QByteArray &line) {
    const QJsonObject o = QJsonDocument::fromJson(line).object();
    const QString text =
        o.value("message").toObject().value("content").toArray().first().toObject().value("text").toString();
    const std::int64_t ts =
        QDateTime::fromString(o.value("timestamp").toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
    return Readings::fromLimitMessage(text, ts, o.value("sessionId").toString());
}

}  // namespace

std::int64_t Scanner::readLines(QFile &file, FileRead &read, UsageCursor &cursor, ScanBatch &batch) {
    std::int64_t position = read.offset;
    while (!file.atEnd()) {
        const QByteArray line = file.readLine();
        // A line still being written has no newline yet; leave it for the
        // next scan.
        if (!line.endsWith('\n'))
            break;
        position += line.size();
        if (line.contains("hit your") && line.contains("<synthetic>")) {
            const std::vector<Reading> hits = limitHitReadings(line);
            batch.readings.insert(batch.readings.end(), hits.begin(), hits.end());
            continue;
        }
        Message m;
        QString cwd;
        const bool billable = parseLine(line, m, read.settled ? nullptr : &cwd);
        if (!cwd.isEmpty() && folderKey(cwd) == read.folder) {
            if (!read.projectsBefore)
                read.projectsBefore = cursor.projects;
            rememberProject(cursor, read.folder, canonicalProject(cwd), batch);
            read.settled = true;
        }
        if (!billable)
            continue;
        m.project = toStd(projectFor(cursor, read.folder));
        batch.messages.push_back(m);
    }
    return position;
}

void Scanner::finishRepair(FileRead &read, UsageCursor &cursor, ScanBatch &batch) {
    const QString &folder = read.folder;
    if (m_repair.count(toStd(folder)) == 0 || m_withhold == toStd(folder))
        return;
    // The folder's last file: no cwd named it, or the link has been
    // waiting; either way its stored path is replaced now.
    if (!read.projectsBefore)
        read.projectsBefore = cursor.projects;
    if (cursor.projects.count(toStd(folder)) == 0)
        rememberProject(cursor, folder, decodeFolder(folder), batch);
    const auto waiting = m_deferred.find(toStd(folder));
    if (waiting != m_deferred.end()) {
        batch.projects.push_back(waiting->second);
        m_deferred.erase(waiting);
    }
    // A file that could not be opened still holds rows under the old
    // path: the folder stays suspect, and the next scan repairs it whole.
    batch.reattributed = m_skipped.count(toStd(folder)) == 0;
    if (m_skipped.count(toStd(folder)) > 0)
        batch.projects.erase(
            std::remove_if(batch.projects.begin(), batch.projects.end(),
                           [&folder](const ProjectLink &link) { return link.folder == toStd(folder); }),
            batch.projects.end());
}

ScanResult Scanner::scanFile(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) {
    ScanResult result;
    const QFileInfo info(toQt(unit));
    if (!info.isFile() || !info.absoluteFilePath().startsWith(m_root + "/"))
        return result;

    const auto read = cursor.positions.find(toStd(info.absoluteFilePath()));
    std::int64_t offset = read != cursor.positions.end() ? read->second : 0;
    const std::int64_t size = info.size();
    if (size < offset)  // Rewritten or truncated: read it again from the top.
        offset = 0;
    if (size == offset)
        return result;

    QFile file(info.absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly) || !file.seek(offset)) {
        m_skipped.insert(toStd(folderOf(info.absoluteFilePath())));  // its folder cannot be called repaired
        return result;
    }

    FileRead state;
    state.folder = folderOf(info.absoluteFilePath());
    state.offset = offset;
    // Settled once a cwd that encodes to the folder has been seen (or was in an
    // earlier scan): the agent cds around during a session, so a cwd that does
    // not encode to the folder says nothing about it. A stored path equal to
    // the decoded name may be only that guess, so such a folder keeps looking.
    const auto stored = cursor.projects.find(toStd(state.folder));
    state.settled = stored != cursor.projects.end() && toQt(stored->second) != decodeFolder(state.folder)
                    && pathFitsFolder(toQt(stored->second), state.folder);

    ScanBatch batch;
    batch.path = toStd(info.absoluteFilePath());
    batch.size = size;
    const std::int64_t position = readLines(file, state, cursor, batch);
    batch.offset = position;
    finishRepair(state, cursor, batch);
    const int written = sink(batch);
    if (written < 0) {
        if (state.projectsBefore)
            cursor.projects = std::move(*state.projectsBefore);
        result.failed = true;  // not stored, so not read: the next scan starts at the same line
        return result;
    }
    result.messages = written;
    cursor.positions.insert_or_assign(batch.path, batch.offset);
    result.files = position > offset ? 1 : 0;
    result.bytes = position - offset;
    return result;
}

void Scanner::beginRepair(UsageCursor &cursor) {
    m_repair.clear();
    m_deferred.clear();
    m_skipped.clear();
    m_withhold.clear();
    // Folders stored under a path that cannot be theirs are forgotten and
    // their files read from the top: the rows already written for them are
    // replaced one by one (a response has one row), so only those move.
    for (const auto &[folder, path] : cursor.projects)
        if (!pathFitsFolder(toQt(path), toQt(folder)))
            m_repair.insert(folder);
    for (const std::string &folder : m_repair) {
        cursor.projects.erase(folder);
        const std::string prefix = toStd(folderPrefix(toQt(folder)));
        for (auto at = cursor.positions.lower_bound(prefix);
             at != cursor.positions.end() && at->first.compare(0, prefix.size(), prefix) == 0;)
            at = cursor.positions.erase(at);
    }
}

// Only files that grew (or shrank) are opened, so an idle scan is one stat per
// transcript. Adds the bytes to read to `total`.
QVector<Scanner::PendingFile> Scanner::pendingFiles(const std::map<std::string, std::int64_t> &offsets,
                                                    std::int64_t *total) const {
    QVector<PendingFile> pending;
    QDirIterator it(m_root, {"*.jsonl"}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo info(it.next());
        const std::int64_t size = info.size();
        const auto seen = offsets.find(toStd(info.absoluteFilePath()));
        const std::int64_t offset = seen != offsets.end() ? seen->second : 0;
        if (size == offset)
            continue;
        pending.append({info.absoluteFilePath(), size});
        *total += size > offset ? size - offset : size;
    }
    return pending;
}

ScanResult Scanner::scanAll(UsageCursor &cursor, const BatchSink &sink, const ScanProgress &progress) {
    beginRepair(cursor);
    const std::map<std::string, std::int64_t> offsets = cursor.positions;

    std::int64_t total = 0;
    const QVector<PendingFile> pending = pendingFiles(offsets, &total);

    std::map<std::string, qsizetype> lastOf;
    for (qsizetype i = 0; i < pending.size(); ++i)
        lastOf[toStd(folderOf(pending[i].path))] = i;
    ScanResult result;
    std::int64_t done = 0;
    qsizetype index = 0;
    for (const auto &file : std::as_const(pending)) {
        const std::string folder = toStd(folderOf(file.path));
        m_withhold = m_repair.count(folder) > 0 && lastOf[folder] != index ? folder : std::string();
        ++index;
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
    m_withhold.clear();
    m_repair.clear();
    return result;
}
