#include "infra/agy/scanner.h"

#include "infra/agy/models.h"
#include "infra/plain/files.h"
#include "infra/plain/isotime.h"
#include "infra/plain/json.h"
#include "infra/plain/text.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <istream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {
constexpr const char *TranscriptTail = "/.system_generated/logs/transcript.jsonl";
constexpr std::int64_t Chunk = std::int64_t{64} * 1024;
// A line longer than this is skipped, whole, and stands in the cursor as a marker.
constexpr std::size_t MaxLine = std::size_t{4} * 1024 * 1024;
constexpr const char *OversizeLine = "#oversize";
// A scan stores what it has read in batches of at most this many responses.
constexpr std::size_t BatchMessages = 500;
// How long a transcript may stay unchanged before a missing parent summary is given up on.
constexpr std::chrono::hours GiveUpOnParent{1};
// How far back a resumed scan looks for the model the lines it reads inherit.
constexpr std::int64_t ModelLookback = std::int64_t{1} * 1024 * 1024;

std::string tailKey(const std::string &path) { return path + "#tail"; }

// The bytes in [from, to); nullopt when they can't all be read.
std::optional<std::string> bytesBetween(std::istream &file, std::int64_t from, std::int64_t to) {
    std::string bytes(static_cast<std::size_t>(to - from), '\0');
    file.clear();
    if (!file.seekg(from) || !file.read(bytes.data(), to - from))
        return std::nullopt;
    return bytes;
}

// The line (without its newline) that ends at offset, when the byte before
// offset is a newline; nullopt when it is not, or the file cannot be read. A
// line longer than MaxLine reads as the marker the forward scan stored for it.
std::optional<std::string> lineEndingAt(std::istream &file, std::int64_t offset) {
    if (offset <= 0 || bytesBetween(file, offset - 1, offset) != "\n")
        return std::nullopt;
    std::string line;  // built back to front
    std::int64_t end = offset - 1;
    while (end > 0 && line.size() <= MaxLine) {
        const std::int64_t start = std::max<std::int64_t>(0, end - Chunk);
        const std::optional<std::string> piece = bytesBetween(file, start, end);
        if (!piece)
            return std::nullopt;
        const std::size_t newline = piece->rfind('\n');
        if (newline != std::string::npos) {
            line.insert(0, *piece, newline + 1, std::string::npos);
            break;
        }
        line.insert(0, *piece);
        end = start;
    }
    return line.size() > MaxLine ? OversizeLine : line;
}

// The model the last line before offset that names one names, looking back a
// bounded way: what the lines after it inherit, as in a single pass.
std::string modelBefore(std::istream &file, std::int64_t offset) {
    const std::int64_t start = std::max<std::int64_t>(0, offset - ModelLookback);
    const std::string bytes = bytesBetween(file, start, offset).value_or("");
    std::string_view text = bytes;
    while (!text.empty()) {
        const std::size_t newline = text.substr(0, text.size() - 1).rfind('\n');
        // A line cut by the lookback's start is not whole.
        if (newline == std::string_view::npos && start > 0)
            break;
        const std::size_t from = newline == std::string_view::npos ? 0 : newline + 1;
        const std::string_view line = text.substr(from);
        if (Plain::contains(line, "\"model\"")) {
            const Plain::Json json(line);
            const std::string model = json.root()["model"].text();
            if (!model.empty())
                return model;
        }
        text = text.substr(0, from);
    }
    return {};
}

enum class Line : std::uint8_t { Complete, Oversize, Partial, End };

// The next line without its newline, and how many bytes it takes in the file.
// At most MaxLine of it is kept: a longer one is read through to its newline
// and dropped. One that has no newline yet (still being written) is Partial.
Line nextLine(std::istream &file, std::string &line, std::int64_t &length) {
    line.clear();
    length = 0;
    char c = '\0';
    // Through the stream, not its buffer, which throws when the disk fails.
    while (file.get(c)) {
        ++length;
        if (c == '\n')
            return line.size() > MaxLine ? Line::Oversize : Line::Complete;
        if (line.size() <= MaxLine)
            line.push_back(c);
    }
    return length == 0 ? Line::End : Line::Partial;
}

// Whether a file was last written to long enough ago.
bool quietFor(const std::string &path, std::chrono::hours time) {
    std::error_code error;
    const std::filesystem::file_time_type written = std::filesystem::last_write_time(path, error);
    return !error && std::filesystem::file_time_type::clock::now() - written > time;
}
}

AgyScanner::AgyScanner(const std::string &brainDir, AgyWorkspaces::Opener workspaces)
    : m_root(Plain::absolutePath(brainDir)), m_open(std::move(workspaces)) {}

std::int64_t AgyScanner::checksum(std::string_view line) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const char c : line) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ULL;
    }
    return static_cast<std::int64_t>(hash >> 1U);
}

std::string AgyScanner::conversationOf(const std::string &path) const { return Plain::firstFolder(m_root, path); }

std::int64_t AgyScanner::resumeOffset(const std::string &path, std::int64_t size, const UsageCursor &cursor) {
    const auto read = cursor.positions.find(path);
    const std::int64_t offset = read != cursor.positions.end() ? read->second : 0;
    if (offset <= 0 || size < offset)  // shrunk: rewritten
        return 0;
    const auto tail = cursor.positions.find(tailKey(path));
    if (tail == cursor.positions.end())
        return 0;
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open())
        return 0;
    const std::optional<std::string> last = lineEndingAt(file, offset);
    return last && checksum(*last) == tail->second ? offset : 0;
}

bool AgyScanner::parseLine(std::string_view line, const std::string &conversation, std::string &model,
                           Message &message) {
    // Most steps cost nothing and name nothing: skip them before a JSON parse.
    if (!Plain::contains(line, "_tokens\"") && !Plain::contains(line, "\"model\""))
        return false;
    const Plain::Json json(line);
    const Plain::JsonValue o = json.root();
    const std::string named = o["model"].text();
    if (!named.empty())
        model = named;
    Tokens tokens;
    tokens.input = o["input_tokens"].integer();
    tokens.output = o["output_tokens"].integer();
    tokens.cacheRead = o["cache_read_tokens"].integer();
    if (tokens.total() <= 0 || tokens.input < 0 || tokens.output < 0 || tokens.cacheRead < 0)
        return false;
    // A step still running may be written again when it is done.
    const std::string status = o["status"].text();
    if ((!status.empty() && status != "DONE") || !o["step_index"].isNumber())
        return false;
    const std::int64_t ts = Plain::parseIsoTime(o["created_at"].text());
    if (ts <= 0 || conversation.empty())
        return false;
    message.id = conversation + ":" + std::to_string(o["step_index"].integer());
    message.ts = ts;
    message.session = conversation;
    message.family = AgyModels::family(model.empty() ? "unknown" : model);
    if (!model.empty())
        message.model = model;
    message.tokens = tokens;
    return true;
}

std::string AgyScanner::projectOf(const std::string &conversation, const std::string &transcript) {
    if (!m_workspaces && m_open)
        m_workspaces = m_open();
    if (!m_workspaces)
        return {};
    const AgyWorkspaces::Project found = m_workspaces->projectOf(conversation);
    // A broken chain is retried until the transcript has been quiet for a
    // while, then its own workspace stands.
    return found.settled || quietFor(transcript, GiveUpOnParent) ? found.path : std::string();
}

int AgyScanner::link(const std::string &path, const std::string &conversation, UsageCursor &cursor,
                     const BatchSink &sink) {
    const std::string found = projectOf(conversation, path);
    if (found.empty())
        return 0;
    ScanBatch batch;
    batch.path = path;
    batch.size = Plain::fileSize(path);
    batch.offset = cursor.positions[batch.path];
    batch.projects.push_back({conversation, found, "agy:" + conversation});
    // The rows it moves were counted under the stand-in, and so were the shares held from them.
    batch.reattributed = true;
    const int written = sink(batch);
    if (written >= 0)
        cursor.projects.insert_or_assign(conversation, found);
    return written;
}

ScanResult AgyScanner::scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) {
    const ScanResult result = scanFile(unit, cursor, sink);
    m_workspaces.reset();
    return result;
}

ScanBatch AgyScanner::readBatch(std::istream &file, const std::string &path, const std::string &conversation,
                                Position &at) {
    ScanBatch batch;
    batch.path = path;
    batch.size = Plain::fileSize(path);
    std::string line;
    while (batch.messages.size() < BatchMessages) {
        std::int64_t length = 0;
        const Line kind = nextLine(file, line, length);
        if (kind == Line::End || kind == Line::Partial)
            break;  // a partial line waits for its newline
        at.offset += length;
        at.last = kind == Line::Oversize ? OversizeLine : line;
        Message m;
        if (kind == Line::Complete && parseLine(line, conversation, at.model, m))
            batch.messages.push_back(std::move(m));
    }
    // Whatever was read past the last whole line is read again, whole, next time.
    file.clear();
    file.seekg(at.offset);
    batch.offset = at.offset;
    return batch;
}

bool AgyScanner::store(const ScanBatch &batch, const std::string &last, UsageCursor &cursor, const BatchSink &sink,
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
std::optional<std::map<std::string, std::string>>
AgyScanner::attribute(ScanBatch &batch, const std::string &conversation, Charge &charge, UsageCursor &cursor) {
    std::optional<std::map<std::string, std::string>> before;
    if (!charge.asked) {
        charge.asked = true;
        const std::string found = projectOf(conversation, batch.path);
        if (!found.empty()) {
            charge.project = found;
            before = cursor.projects;
            cursor.projects.insert_or_assign(conversation, charge.project);
            batch.projects.push_back({conversation, charge.project, "agy:" + conversation});
            // Earlier responses were stored under the stand-in, and shares held from them.
            batch.reattributed = charge.earlier;
        }
    }
    for (Message &m : batch.messages)
        m.project = charge.project.empty() ? "agy:" + conversation : charge.project;
    return before;
}

ScanResult AgyScanner::scanFile(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) {
    ScanResult result;
    const std::string path = Plain::absolutePath(unit);
    if (!Plain::isFile(path) || !Plain::startsWith(path, m_root + "/"))
        return result;
    const std::int64_t size = Plain::fileSize(path);
    const std::int64_t offset = resumeOffset(path, size, cursor);
    if (size == offset && (size == 0 || cursor.positions.count(tailKey(path)) > 0))
        return result;
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        result.unread = 1;
        return result;
    }
    // The lines after the offset inherit the model the lines before it named.
    Position at{offset, {}, offset > 0 ? modelBefore(file, offset) : std::string()};
    file.clear();
    if (!file.seekg(offset))
        return result;

    const std::string conversation = conversationOf(path);
    const auto known = cursor.projects.find(conversation);
    Charge charge{known != cursor.projects.end() ? known->second : std::string(), known != cursor.projects.end(),
                  offset > 0};
    std::int64_t consumed = offset;
    while (true) {
        ScanBatch batch = readBatch(file, path, conversation, at);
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
        std::string path;
        std::int64_t work = 0;
    };
    std::vector<Pending> pending;
    std::int64_t total = 0;
    ScanResult result;
    Plain::Listing conversations = Plain::list(m_root);
    result.unread = conversations.complete ? 0 : 1;
    // A conversation moved elsewhere and linked back still counts.
    std::vector<std::string> &directories = conversations.directories;
    directories.insert(directories.end(), conversations.links.begin(), conversations.links.end());
    for (const std::string &directory : directories) {
        const std::string path = directory + TranscriptTail;
        if (!Plain::isFile(path))
            continue;
        const std::int64_t size = Plain::fileSize(path);
        const std::int64_t offset = resumeOffset(path, size, cursor);
        if (size == offset && (size == 0 || cursor.positions.count(tailKey(path)) > 0)) {
            // Nothing new, but the conversation may have been read before its
            // summary existed: link it now, which moves its stand-in rows.
            const std::string conversation = conversationOf(path);
            if (size > 0 && cursor.projects.count(conversation) == 0)
                result.failed = link(path, conversation, cursor, sink) < 0 || result.failed;
            continue;
        }
        pending.push_back({path, size - offset});
        total += size - offset;
    }
    std::int64_t done = 0;
    for (const Pending &file : pending) {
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
    m_workspaces.reset();
    return result;
}
