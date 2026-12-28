#include "infra/chatgpt/scanner.h"

#include "infra/plain/files.h"
#include "infra/plain/gitorigin.h"
#include "infra/plain/isotime.h"
#include "infra/plain/json.h"
#include "infra/plain/lines.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {
bool monthly(std::string_view name) {
    return name.size() == 13 && name.substr(7) == ".jsonl" && name[4] == '-'
           && name.substr(0, 4).find_first_not_of("0123456789") == std::string_view::npos
           && name.substr(5, 2).find_first_not_of("0123456789") == std::string_view::npos && name.substr(5, 2) >= "01"
           && name.substr(5, 2) <= "12";
}

bool count(Plain::JsonValue value, std::int64_t &tokens) {
    if (!value.exists())
        return true;
    tokens = value.integer();
    return value.isNumber() && tokens >= 0 && tokens <= 2147483647 && static_cast<double>(tokens) == value.number();
}

// Which run a line belongs to, from what Adjutant wrote in it at the time and
// nothing else: this process may serve another run. Empty when it says
// nothing, as lines from before Adjutant did.
UsageAttribution attributionOf(Plain::JsonValue row) {
    UsageAttribution said;
    said.agentId = row["agent_id"].text();
    said.runtime = row["runtime"].text();
    said.flowTeamId = row["flow_team_id"].text();
    said.flowProjectId = row["flow_project_id"].text();
    said.flowInstanceId = row["flow_instance_id"].text();
    said.flowWorkItemId = row["flow_work_item_id"].text();
    said.flowWorkerRunId = row["flow_worker_run_id"].text();
    said.turnId = row["turn_id"].text();
    return said;
}

bool parse(std::string_view line, Message &message, UsageAttribution &attribution) {
    const Plain::Json json(line);
    const auto row = json.root();
    if (row["provider"].text() != ChatGPTScanner::ProviderId || row["error"].exists() || row["error_code"].exists()
        || row["type"].exists() || row["kind"].exists())
        return false;
    message.id = row["response_id"].text();
    message.ts = Plain::parseIsoTime(row["time"].text());
    if (message.id.empty() || message.ts <= 0 || message.ts > Reading::MaxTime)
        return false;
    Tokens &used = message.tokens;
    std::int64_t reasoning = 0;
    if (!count(row["input_tokens"], used.input) || !count(row["output_tokens"], used.output)
        || !count(row["cached_input_tokens"], used.cacheRead) || !count(row["reasoning_tokens"], reasoning)
        || used.cacheRead > used.input || reasoning > used.output)
        return false;
    used.input -= used.cacheRead;  // Reasoning is already included in output.
    message.session = row["session_id"].text();
    message.model = row["model"].text();
    message.recordedAccount = row["account"].text();
    attribution = attributionOf(row);
    return used.total() > 0;
}

// When a Retry-After says to try again, by the time of the answer it came
// with: a number of seconds, or an HTTP date. 0 when it is neither.
std::int64_t retryTime(Plain::JsonValue value, std::int64_t ts) {
    std::int64_t seconds = -1;
    if (value.isNumber()) {
        if (value.number() >= 0)
            seconds = value.integer();
    } else {
        const std::string text = value.text();
        const char *last = std::next(text.data(), static_cast<std::ptrdiff_t>(text.size()));
        const auto [end, error] = std::from_chars(text.data(), last, seconds);
        if (error != std::errc() || end != last || text.front() == '-')
            return Plain::parseHttpDate(text);
    }
    return seconds >= 0 && seconds <= (Reading::MaxTime - ts) / 1000 ? ts + (seconds * 1000) : 0;
}

// When the plan resets, as Adjutant recorded it: a UTC time, or else whole
// seconds after the limit was hit. The provider seldom says, so mostly 0; so is
// what isn't a time after `ts`.
std::int64_t resetTime(Plain::JsonValue row, std::int64_t ts) {
    const std::string text = row["resets_at"].text();
    // Without its zone it would be read as this machine's time.
    const std::int64_t at = !text.empty() && text.back() == 'Z' ? Plain::parseIsoTime(text) : 0;
    if (at > ts && at <= Reading::MaxTime)
        return at;
    const Plain::JsonValue in = row["resets_in_seconds"];
    const std::int64_t seconds = in.integer();
    const bool whole = in.isNumber() && static_cast<double>(seconds) == in.number();
    return whole && seconds > 0 && seconds <= (Reading::MaxTime - ts) / 1000 ? ts + (seconds * 1000) : 0;
}

bool parseLimit(std::string_view line, LimitEvent &limit) {
    const Plain::Json json(line);
    const auto row = json.root();
    if (row["provider"].text() != ChatGPTScanner::ProviderId || row["type"].exists() || row["kind"].exists())
        return false;
    limit.provider = ChatGPTScanner::ProviderId;
    limit.account = row["account"].text();
    limit.code = row["error_code"].text();
    limit.ts = Plain::parseIsoTime(row["time"].text());
    if (limit.code.empty() || limit.ts <= 0 || limit.ts > Reading::MaxTime)
        return false;
    limit.session = row["session_id"].text();
    limit.model = row["model"].text();
    limit.retryAt = retryTime(row["retry_after"], limit.ts);
    limit.resetsAt = resetTime(row, limit.ts);
    limit.attribution = attributionOf(row);
    return true;
}

constexpr std::size_t BatchRows = 500;

// Puts what a line of a ledger says in the batch, if it says something.
void takeLine(const std::string &line, bool limits, ScanBatch &batch) {
    if (limits) {
        if (LimitEvent limit; parseLimit(line, limit))
            batch.limits.push_back(std::move(limit));
        return;
    }
    Message message;
    UsageAttribution attribution;
    if (parse(line, message, attribution)) {
        batch.messages.push_back(std::move(message));
        batch.attributions.push_back(std::move(attribution));
        batch.ends.push_back(batch.offset);
    }
}

bool readBatch(std::istream &file, bool limits, ScanBatch &batch) {
    const auto start = batch.offset;
    std::string line;
    while (batch.offset < batch.size && batch.offset - start < Plain::BatchBytes && batch.messages.size() < BatchRows
           && batch.limits.size() < BatchRows) {
        std::int64_t bytes = 0;
        const auto status = Plain::nextLine(file, line, bytes);
        if (status == Plain::Line::Unreadable)
            return false;
        if (status == Plain::Line::Partial || status == Plain::Line::End)
            break;
        batch.offset += bytes;
        if (status == Plain::Line::Complete)
            takeLine(line, limits, batch);
    }
    return true;
}
}

ChatGPTScanner::ChatGPTScanner(const std::string &state, std::string project, const std::string &workspace,
                               std::string account, Reads reads)
    : m_root(Plain::absolutePath(state) + "/usage"),
      m_limits(reads == Reads::UsageAndLimits ? Plain::absolutePath(state) + "/limits" : std::string()),
      m_project(std::move(project)), m_account(std::move(account)) {
    if (m_project.empty() && !workspace.empty()) {
        const std::string path = Plain::absolutePath(workspace);
        m_project = Plain::originName(path);
        if (m_project.empty())
            m_project = path.substr(path.rfind('/') + 1);
    }
    if (m_project.empty() || m_project.front() == '/')
        m_project = "unknown";
}

void ChatGPTScanner::attribute(ScanBatch &batch) const {
    for (Message &message : batch.messages) {
        message.project = m_project;
        if (!m_account.empty())
            message.recordedAccount = m_account;
    }
    if (!m_account.empty())
        for (LimitEvent &limit : batch.limits)
            limit.account = m_account;
    // One that names no account is nobody's limit.
    batch.limits.erase(std::remove_if(batch.limits.begin(), batch.limits.end(),
                                      [](const LimitEvent &limit) { return limit.account.empty(); }),
                       batch.limits.end());
}

ScanResult ChatGPTScanner::scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) {
    ScanResult result;
    const auto slash = unit.rfind('/');
    const std::string folder = unit.substr(0, slash);
    const bool limits = !m_limits.empty() && folder == m_limits;
    if ((folder != m_root && !limits) || !monthly(unit.substr(slash + 1)))
        return result;
    const auto size = Plain::fileSize(unit);
    std::ifstream file(unit, std::ios::binary);
    if (!size || !file) {
        ++result.unread;
        return result;
    }
    auto &offset = cursor.positions[unit];
    if (offset < 0 || offset > *size)
        offset = 0;
    file.seekg(offset);
    while (offset < *size) {
        ScanBatch batch;
        batch.path = unit;
        batch.size = *size;
        batch.offset = offset;
        const bool readable = readBatch(file, limits, batch);
        if (!readable)
            ++result.unread;
        if (batch.offset == offset)
            break;
        attribute(batch);
        const int stored = sink(batch);
        if (stored < 0) {
            result.failed = true;
            break;
        }
        result.files = 1;
        result.bytes += batch.offset - offset;
        result.messages += stored;
        offset = batch.offset;
        if (!readable)
            break;
    }
    return result;
}

ScanResult ChatGPTScanner::scanAll(UsageCursor &cursor, const BatchSink &sink, const ScanProgress &progress) {
    auto listing = Plain::list(m_root);
    std::sort(listing.files.begin(), listing.files.end());
    ScanResult result;
    result.unread = listing.complete ? 0 : 1;
    // The usage goes first: a hub that can't take limits still gets it.
    if (!m_limits.empty()) {
        auto limits = Plain::list(m_limits);
        std::sort(limits.files.begin(), limits.files.end());
        listing.files.insert(listing.files.end(), limits.files.begin(), limits.files.end());
        result.unread += limits.complete ? 0 : 1;
    }
    std::int64_t done = 0;
    for (const auto &path : listing.files) {
        const auto part = scanUnit(path, cursor, sink);
        result.files += part.files;
        result.bytes += part.bytes;
        result.messages += part.messages;
        result.unread += part.unread;
        if (part.failed) {
            result.failed = true;
            break;
        }
        if (progress)
            progress(++done, static_cast<std::int64_t>(listing.files.size()));
    }
    return result;
}
