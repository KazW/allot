#include "infra/chatgpt/scanner.h"

#include "infra/plain/files.h"
#include "infra/plain/gitorigin.h"
#include "infra/plain/isotime.h"
#include "infra/plain/json.h"
#include "infra/plain/lines.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <string>
#include <string_view>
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

bool parse(std::string_view line, Message &message) {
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
    return used.total() > 0;
}

bool readBatch(std::istream &file, ScanBatch &batch) {
    const auto start = batch.offset;
    std::string line;
    while (batch.offset < batch.size && batch.offset - start < Plain::BatchBytes && batch.messages.size() < 500) {
        std::int64_t bytes = 0;
        const auto status = Plain::nextLine(file, line, bytes);
        if (status == Plain::Line::Unreadable)
            return false;
        if (status == Plain::Line::Partial || status == Plain::Line::End)
            break;
        batch.offset += bytes;
        Message message;
        if (status == Plain::Line::Complete && parse(line, message)) {
            batch.messages.push_back(std::move(message));
            batch.ends.push_back(batch.offset);
        }
    }
    return true;
}
}

ChatGPTScanner::ChatGPTScanner(const std::string &state, std::string project, const std::string &workspace,
                               std::string account)
    : m_root(Plain::absolutePath(state) + "/usage"), m_project(std::move(project)), m_account(std::move(account)) {
    if (m_project.empty() && !workspace.empty()) {
        const std::string path = Plain::absolutePath(workspace);
        m_project = Plain::originName(path);
        if (m_project.empty())
            m_project = path.substr(path.rfind('/') + 1);
    }
    if (m_project.empty() || m_project.front() == '/')
        m_project = "unknown";
}

ScanResult ChatGPTScanner::scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) {
    ScanResult result;
    const auto slash = unit.rfind('/');
    if (unit.substr(0, slash) != m_root || !monthly(unit.substr(slash + 1)))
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
        const bool readable = readBatch(file, batch);
        if (!readable)
            ++result.unread;
        if (batch.offset == offset)
            break;
        for (Message &message : batch.messages) {
            message.project = m_project;
            if (!m_account.empty())
                message.recordedAccount = m_account;
        }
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
