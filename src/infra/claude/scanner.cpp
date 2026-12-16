#include "infra/claude/scanner.h"

#include "infra/claude/models.h"
#include "infra/plain/files.h"
#include "infra/plain/isotime.h"
#include "infra/plain/json.h"
#include "infra/plain/lines.h"
#include "infra/plain/text.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <ios>
#include <istream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using Plain::contains;
using Plain::endsWith;
using Plain::Line;
using Plain::startsWith;

namespace {
// A scan stores what it has read in batches of about this many responses.
constexpr std::size_t BatchMessages = 2000;
}  // namespace

Scanner::Scanner(const std::string &projectsDir, LimitReader limits)
    : m_root(Plain::absolutePath(projectsDir)), m_limits(std::move(limits)) {}

std::string Scanner::canonicalProject(const std::string &cwd) {
    std::string path = Plain::cleanPath(cwd);
    const std::size_t worktree = path.find("/.claude/worktrees/");
    if (worktree != std::string::npos && worktree > 0)
        path.resize(worktree);
    return path;
}

std::string Scanner::decodeFolder(const std::string &folder) {
    std::string path = folder;
    std::replace(path.begin(), path.end(), '-', '/');
    return startsWith(path, "/") ? path : "/" + path;
}

std::string Scanner::folderKey(const std::string &directory) {
    std::string key;
    key.reserve(directory.size());
    for (const char c : directory) {
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        const auto byte = static_cast<unsigned char>(c);
        if (alnum)
            key.push_back(c);
        else if (byte < 0x80 || byte >= 0xC0)       // a character's first byte; the others add nothing
            key.append(byte >= 0xF0 ? 2 : 1, '-');  // four bytes are a pair in UTF-16
    }
    return key;
}

bool Scanner::pathFitsFolder(const std::string &path, const std::string &folder) {
    const std::string key = folderKey(path);
    return key == folder || startsWith(folder, key + "--claude-worktrees-");
}

std::string Scanner::folderPrefix(const std::string &folder) const { return m_root + "/" + folder + "/"; }

std::string Scanner::folderOf(const std::string &path) const { return Plain::firstFolder(m_root, path); }

std::string Scanner::projectFor(const UsageCursor &cursor, const std::string &folder) {
    const auto known = cursor.projects.find(folder);
    return known != cursor.projects.end() ? known->second : decodeFolder(folder);
}

void Scanner::rememberProject(UsageCursor &cursor, const std::string &folder, const std::string &path,
                              ScanBatch &batch) {
    const auto known = cursor.projects.find(folder);
    if ((known != cursor.projects.end() ? known->second : std::string()) == path)
        return;
    cursor.projects.insert_or_assign(folder, path);
    // Rows written before the folder's real path was known used the decoded
    // folder name; the ledger moves the stored ones over, and so do the ones
    // of this batch.
    const std::string provisional = decodeFolder(folder);
    const ProjectLink link{folder, path, provisional};
    // A repair stores it at the very end, when every row is known to have moved.
    if (m_repair.count(link.folder) > 0)
        m_deferred.insert_or_assign(link.folder, link);
    else
        batch.projects.push_back(link);
    for (Message &m : batch.messages)
        if (m.project == provisional)
            m.project = path;
}

namespace {
Tokens tokensOf(Plain::JsonValue usage) {
    Tokens t;
    t.input = usage["input_tokens"].integer();
    t.output = usage["output_tokens"].integer();
    t.cacheRead = usage["cache_read_input_tokens"].integer();
    const Plain::JsonValue creation = usage["cache_creation"];
    if (!creation.first().exists()) {
        t.cacheWrite5m = usage["cache_creation_input_tokens"].integer();
    } else {
        t.cacheWrite5m = creation["ephemeral_5m_input_tokens"].integer();
        t.cacheWrite1h = creation["ephemeral_1h_input_tokens"].integer();
    }
    return t;
}
}

bool Scanner::parseLine(std::string_view line, Message &message, std::string *cwd) {
    // Most lines are user turns, tool results, and file snapshots; skip them
    // before paying for a JSON parse. Only cwd-bearing lines are parsed when
    // the caller still needs the folder's project path.
    const bool assistant = contains(line, "\"assistant\"") && contains(line, "\"usage\"");
    if (!assistant && !(cwd && cwd->empty() && contains(line, "\"cwd\"")))
        return false;

    const Plain::Json json(line);
    const Plain::JsonValue o = json.root();
    if (cwd && cwd->empty())
        *cwd = o["cwd"].text();
    if (!assistant || o["type"].text() != "assistant")
        return false;

    const Plain::JsonValue msg = o["message"];
    const std::string id = msg["id"].text();
    const std::string model = msg["model"].text();
    const Plain::JsonValue usage = msg["usage"];
    if (id.empty() || !usage.first().exists() || model.empty() || model.front() == '<')
        return false;

    // Agentic turns report each underlying API call in iterations[] and may
    // leave the top-level counts at zero, so the iterations win when present.
    Tokens tokens;
    for (Plain::JsonValue call = usage["iterations"].first(); call.exists(); call = call.next())
        tokens += tokensOf(call);
    if (tokens.total() == 0)
        tokens = tokensOf(usage);
    if (tokens.total() == 0)
        return false;

    message.id = id;
    message.ts = Plain::parseIsoTime(o["timestamp"].text());
    if (o["sessionId"].isString())
        message.session = o["sessionId"].text();
    message.model = model;
    message.family = ClaudeModels::family(model, usage["speed"].text());
    message.tokens = tokens;
    return message.ts > 0;
}

ScanResult Scanner::scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) {
    // A folder whose stored path is wrong is repaired by a full scan, which
    // reads all of its files; one file alone would fix the path and strand
    // the rest.
    const std::string folder = folderOf(Plain::absolutePath(unit));
    const auto known = cursor.projects.find(folder);
    if (known != cursor.projects.end() && !pathFitsFolder(known->second, folder))
        return {};
    return scanFile(unit, cursor, sink);
}

std::vector<Reading> Scanner::limitHits(std::string_view line) const {
    if (!m_limits)
        return {};
    const Plain::Json json(line);
    const Plain::JsonValue o = json.root();
    return m_limits(o["message"]["content"].first()["text"].text(), Plain::parseIsoTime(o["timestamp"].text()),
                    o["sessionId"].text());
}

void Scanner::settleProject(const std::string &cwd, FileRead &read, UsageCursor &cursor, ScanBatch &batch) {
    if (cwd.empty() || folderKey(cwd) != read.folder)
        return;
    if (!read.projectsBefore)
        read.projectsBefore = cursor.projects;
    rememberProject(cursor, read.folder, canonicalProject(cwd), batch);
    read.settled = true;
}

Line Scanner::readLines(std::istream &file, FileRead &read, UsageCursor &cursor, ScanBatch &batch) {
    // A line read past the end of the last batch is read again.
    file.clear();
    file.seekg(read.offset);
    std::int64_t lastFind = read.offset;
    std::string line;
    // loop bound: the responses and the bytes a batch may take. A line still
    // being written is left for the next scan.
    while (read.offset - lastFind < Plain::BatchBytes) {
        std::int64_t length = 0;
        const Line kind = Plain::nextLine(file, line, length);
        if (kind != Line::Complete && kind != Line::Oversize)
            return kind;
        Message m;
        std::string cwd;
        // Claude Code writes "You've hit your weekly limit · resets ..." when a
        // limit stops a session: an exact 100% reading of that window.
        const bool limit = contains(line, "hit your") && contains(line, "<synthetic>");
        const bool billable = kind == Line::Complete && !limit && parseLine(line, m, read.settled ? nullptr : &cwd);
        // A response is written once for each part it has, with the same id:
        // they stay in one batch, where the last can be told from the others.
        if (billable && batch.messages.size() >= BatchMessages && m.id != batch.messages.back().id)
            return Line::Complete;
        read.offset += length;
        if (limit && kind == Line::Complete) {
            const std::vector<Reading> hits = limitHits(line);
            batch.readings.insert(batch.readings.end(), hits.begin(), hits.end());
        }
        settleProject(cwd, read, cursor, batch);
        if (!billable)
            continue;
        m.project = projectFor(cursor, read.folder);
        batch.messages.push_back(std::move(m));
        batch.ends.push_back(read.offset);
        lastFind = read.offset;
    }
    return Line::Complete;
}

void Scanner::finishRepair(FileRead &read, UsageCursor &cursor, ScanBatch &batch) {
    const std::string &folder = read.folder;
    if (m_repair.count(folder) == 0 || m_withhold == folder)
        return;
    // The folder's last file: no cwd named it, or the link has been
    // waiting; either way its stored path is replaced now.
    if (!read.projectsBefore)
        read.projectsBefore = cursor.projects;
    if (cursor.projects.count(folder) == 0)
        rememberProject(cursor, folder, decodeFolder(folder), batch);
    const auto waiting = m_deferred.find(folder);
    if (waiting != m_deferred.end()) {
        batch.projects.push_back(waiting->second);
        m_deferred.erase(waiting);
    }
    // A file that could not be opened still holds rows under the old
    // path: the folder stays suspect, and the next scan repairs it whole.
    batch.reattributed = m_skipped.count(folder) == 0;
    if (m_skipped.count(folder) > 0)
        batch.projects.erase(std::remove_if(batch.projects.begin(), batch.projects.end(),
                                            [&folder](const ProjectLink &link) { return link.folder == folder; }),
                             batch.projects.end());
}

ScanResult Scanner::scanFile(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) {
    ScanResult result;
    const std::string path = Plain::absolutePath(unit);
    if (!startsWith(path, m_root + "/"))
        return result;
    const std::optional<std::int64_t> found = Plain::fileSize(path);
    if (!found) {
        m_skipped.insert(folderOf(path));  // its folder cannot be called repaired
        result.unread = 1;
        return result;
    }
    if (!Plain::isFile(path))
        return result;

    const auto read = cursor.positions.find(path);
    std::int64_t offset = read != cursor.positions.end() ? read->second : 0;
    const std::int64_t size = *found;
    if (size < offset)  // Rewritten or truncated: read it again from the top.
        offset = 0;
    if (size == offset)
        return result;

    std::ifstream file(path, std::ios::binary);
    if (!file.is_open() || !file.seekg(offset)) {
        m_skipped.insert(folderOf(path));  // its folder cannot be called repaired
        result.unread = 1;
        return result;
    }

    FileRead state;
    state.path = path;
    state.size = size;
    state.folder = folderOf(path);
    state.offset = offset;
    // Settled once a cwd that encodes to the folder has been seen (or was in an
    // earlier scan): the agent cds around during a session, so a cwd that does
    // not encode to the folder says nothing about it. A stored path equal to
    // the decoded name may be only that guess, so such a folder keeps looking.
    const auto stored = cursor.projects.find(state.folder);
    state.settled = stored != cursor.projects.end() && stored->second != decodeFolder(state.folder)
                    && pathFitsFolder(stored->second, state.folder);

    return scanBatches(file, state, cursor, sink);
}

ScanResult Scanner::scanBatches(std::istream &file, FileRead &state, UsageCursor &cursor, const BatchSink &sink) {
    ScanResult result;
    // loop bound: the batches in the file; each but the last moves the offset on
    for (Line stopped = Line::Complete; stopped == Line::Complete;) {
        ScanBatch batch;
        batch.path = state.path;
        batch.size = state.size;
        const std::int64_t from = state.offset;
        state.projectsBefore.reset();
        stopped = readLines(file, state, cursor, batch);
        batch.offset = state.offset;
        if (stopped == Line::Unreadable) {
            m_skipped.insert(state.folder);
            result.unread = 1;
        }
        if (stopped != Line::Complete)
            finishRepair(state, cursor, batch);
        const int written = sink(batch);
        if (written < 0) {
            if (state.projectsBefore)
                cursor.projects = std::move(*state.projectsBefore);
            result.failed = true;  // not stored, so not read: the next scan starts at the same line
            return result;
        }
        result.messages += written;
        cursor.positions.insert_or_assign(batch.path, batch.offset);
        result.files = result.files > 0 || state.offset > from ? 1 : 0;
        result.bytes += state.offset - from;
    }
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
        if (!pathFitsFolder(path, folder))
            m_repair.insert(folder);
    for (const std::string &folder : m_repair) {
        cursor.projects.erase(folder);
        const std::string prefix = folderPrefix(folder);
        for (auto at = cursor.positions.lower_bound(prefix);
             at != cursor.positions.end() && at->first.compare(0, prefix.size(), prefix) == 0;)
            at = cursor.positions.erase(at);
    }
}

// Only files that grew (or shrank) are opened, so an idle scan is one stat per
// transcript. Adds the bytes to read to `total`.
std::vector<Scanner::PendingFile> Scanner::pendingFiles(const std::map<std::string, std::int64_t> &offsets,
                                                        std::int64_t *total, int *unread) const {
    std::vector<PendingFile> pending;
    std::vector<std::string> directories{m_root};
    // loop bound: the directories under the root; links to others aren't followed
    while (!directories.empty()) {
        const Plain::Listing found = Plain::list(directories.back());
        directories.pop_back();
        *unread += found.complete ? 0 : 1;
        directories.insert(directories.end(), found.directories.begin(), found.directories.end());
        for (const std::string &path : found.files) {
            if (!endsWith(path, ".jsonl"))
                continue;
            // One that can't be looked at is left to scanFile, which says so.
            const std::optional<std::int64_t> known = Plain::fileSize(path);
            const std::int64_t size = known.value_or(0);
            const auto seen = offsets.find(path);
            const std::int64_t offset = seen != offsets.end() ? seen->second : 0;
            if (known && size == offset)
                continue;
            pending.push_back({path, size});
            *total += size > offset ? size - offset : size;
        }
    }
    return pending;
}

ScanResult Scanner::scanAll(UsageCursor &cursor, const BatchSink &sink, const ScanProgress &progress) {
    beginRepair(cursor);
    const std::map<std::string, std::int64_t> offsets = cursor.positions;

    std::int64_t total = 0;
    ScanResult result;
    const std::vector<PendingFile> pending = pendingFiles(offsets, &total, &result.unread);

    std::map<std::string, std::size_t> lastOf;
    for (std::size_t i = 0; i < pending.size(); ++i)
        lastOf[folderOf(pending[i].path)] = i;
    std::int64_t done = 0;
    std::size_t index = 0;
    for (const auto &file : pending) {
        const std::string folder = folderOf(file.path);
        m_withhold = m_repair.count(folder) > 0 && lastOf[folder] != index ? folder : std::string();
        ++index;
        const ScanResult one = scanFile(file.path, cursor, sink);
        result.files += one.files;
        result.bytes += one.bytes;
        result.messages += one.messages;
        result.unread += one.unread;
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
