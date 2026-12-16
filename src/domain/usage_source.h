#pragma once

#include "domain/scan_ledger.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>

struct ScanResult {
    int files = 0;           // units that had something new
    std::int64_t bytes = 0;  // bytes read
    int messages = 0;        // responses written (new or updated)
    bool failed = false;     // a batch could not be stored: the cursor stops before it, so it is read again
    int unread = 0;          // files and folders that are there but couldn't be read
};

using ScanProgress = std::function<void(std::int64_t done, std::int64_t total)>;

// Where a source has got to, as the ledger last stored it. The source treats
// it as its own bookkeeping: it reads the positions to know what is new, and
// writes them as it goes, so a batch it hands over is never read again.
struct UsageCursor {
    std::map<std::string, std::int64_t> positions;  // how far each unit of record (a file) has been read
    std::map<std::string, std::string> projects;    // which project each of the source's folders is
};

// Takes one batch to store, all or nothing; returns how many responses it
// stored, or a negative number when it could not store the batch.
using BatchSink = std::function<int(const ScanBatch &)>;

// Finds the usage a coding agent has recorded since a cursor, as batches.
// Reading is incremental: after the first run it only costs what was appended.
class UsageSource {
  public:
    UsageSource() = default;
    UsageSource(const UsageSource &) = delete;
    UsageSource &operator=(const UsageSource &) = delete;
    UsageSource(UsageSource &&) = delete;
    UsageSource &operator=(UsageSource &&) = delete;
    virtual ~UsageSource() = default;
    virtual ScanResult scanAll(UsageCursor &cursor, const BatchSink &sink, const ScanProgress &progress = {}) = 0;
    // One unit of record, when something else already knows which changed.
    virtual ScanResult scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) = 0;
};
