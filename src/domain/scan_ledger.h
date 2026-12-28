#pragma once

#include "domain/limit_event.h"
#include "domain/reading.h"
#include "domain/usage.h"
#include "domain/usage_attribution.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// A folder of a provider's records belongs to a project path, learned from the
// working directory the transcripts name.
struct ProjectLink {
    std::string folder;
    std::string path;         // empty to forget an invalid link
    std::string provisional;  // stable placeholder, or empty to match provisionalFolder instead
};

// What one scan of one transcript file found, to be stored together.
struct ScanBatch {
    std::string provider;  // whose usage this is; the sync service sets it
    std::string path;
    std::int64_t size = 0;    // the file's size when it was read
    std::int64_t offset = 0;  // how far it has been read now
    std::vector<ProjectLink> projects;
    // The scan re-attributed rows already stored: the shares held from the old
    // attribution are forgotten in the same step, so reports rebuild them.
    bool reattributed = false;
    // A guessed path can change between scans. Keep its source on the rows
    // until the folder's working directory is known.
    std::string provisionalFolder;
    std::vector<Message> messages;
    // Where reading could resume after each message, for a source that can stop
    // between any two; empty when only `offset` will do.
    std::vector<std::int64_t> ends;
    // Which run each message belongs to, for a source whose records say; empty
    // when they never do. Only what is pushed needs it, so it isn't on Message.
    std::vector<UsageAttribution> attributions;
    std::vector<Reading> readings;  // limit hits the transcript recorded
    // Limits hit on a plan without readings, from a source that was asked for them.
    std::vector<LimitEvent> limits;
};

// The bookkeeping of reading transcripts incrementally: how far each file has
// been read and which project each folder is.
class ScanLedger {
  public:
    ScanLedger() = default;
    ScanLedger(const ScanLedger &) = delete;
    ScanLedger &operator=(const ScanLedger &) = delete;
    ScanLedger(ScanLedger &&) = delete;
    ScanLedger &operator=(ScanLedger &&) = delete;
    virtual ~ScanLedger() = default;
    // How far a file has been read; 0 when never.
    [[nodiscard]] virtual std::int64_t offset(const std::string &path) const = 0;
    [[nodiscard]] virtual std::map<std::string, std::int64_t> offsets() const = 0;
    [[nodiscard]] virtual std::map<std::string, std::string> projectFolders(const std::string &provider) const = 0;
    // Stores the batch in one step and returns how many responses were stored.
    // All or nothing: when any write fails nothing is kept (the file stays
    // unread past where it was) and the result is negative.
    virtual int commit(const ScanBatch &batch) = 0;
};
