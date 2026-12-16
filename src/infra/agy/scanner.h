#pragma once

#include "domain/usage.h"
#include "domain/usage_source.h"
#include "infra/agy/workspaces.h"

#include <cstdint>
#include <iosfwd>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

// Reads agy's transcripts (<brain>/<conversation>/.system_generated/logs/
// transcript.jsonl) incrementally. The cursor keeps, per transcript, how many
// bytes were consumed and a checksum of the last consumed line (under
// "<path>#tail"): a file that shrank, whose byte before the offset is not a
// newline, or whose last consumed line changed was rewritten, and is read from
// the top. Ids are idempotent, so reading a step again is harmless. No Qt: it
// also has to run where Qt isn't installed.
class AgyScanner : public UsageSource {
  public:
    // Without an opener every conversation is charged to its stand-in ("agy:<id>").
    explicit AgyScanner(const std::string &brainDir, AgyWorkspaces::Opener workspaces = {});

    ScanResult scanAll(UsageCursor &cursor, const BatchSink &sink, const ScanProgress &progress = {}) override;
    ScanResult scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) override;

    // One transcript line to a Message, or false when the line is not a model
    // call that cost tokens. model carries the last model a line named, for
    // the lines that name none. Pure, so the tests can feed it lines.
    static bool parseLine(std::string_view line, const std::string &conversation, std::string &model, Message &message);
    // A 63-bit FNV-1a hash of a line's bytes, the cursor's checksum of it.
    static std::int64_t checksum(std::string_view line);

  private:
    // Where a scan has got to in one file: the offset consumed, the last
    // consumed line (for the checksum), and the model the lines inherit.
    struct Position {
        std::int64_t offset = 0;
        std::string last;
        std::string model;
        bool unreadable = false;  // the last read failed, rather than meeting the end
    };
    // The project a scan has charged a conversation to so far.
    struct Charge {
        std::string project;
        bool asked = false;    // the summaries were consulted (or the cursor already knew)
        bool earlier = false;  // responses of this conversation were stored before this scan
    };
    std::optional<std::map<std::string, std::string>> attribute(ScanBatch &batch, const std::string &conversation,
                                                                Charge &charge, UsageCursor &cursor);
    // Reads lines until a batch is full or the file has no more complete ones.
    static ScanBatch readBatch(std::istream &file, const std::string &path, const std::string &conversation,
                               Position &at);
    // Hands a batch over, then the checksum of its last line; false when refused.
    static bool store(const ScanBatch &batch, const std::string &last, UsageCursor &cursor, const BatchSink &sink,
                      ScanResult &result);
    ScanResult scanFile(const std::string &unit, UsageCursor &cursor, const BatchSink &sink);
    [[nodiscard]] std::string conversationOf(const std::string &path) const;
    [[nodiscard]] static std::int64_t resumeOffset(const std::string &path, std::int64_t size,
                                                   const UsageCursor &cursor);
    // The conversation's project; empty while it is not known for good: the
    // summary is missing, or its chain of parents is broken and the
    // transcript has been written to too recently to give up on the parent.
    std::string projectOf(const std::string &conversation, const std::string &transcript);
    // Stores a conversation's project link alone; negative when the sink refuses it.
    int link(const std::string &path, const std::string &conversation, UsageCursor &cursor, const BatchSink &sink);

    std::string m_root;
    AgyWorkspaces::Opener m_open;
    std::unique_ptr<AgyWorkspaces> m_workspaces;  // opened when a scan first needs it
};
