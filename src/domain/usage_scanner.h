#pragma once

#include <QString>
#include <QtGlobal>
#include <functional>

struct ScanResult {
    int files = 0;     // sources that had something new
    qint64 bytes = 0;  // bytes read
    int messages = 0;  // responses written (new or updated)
};

using ScanProgress = std::function<void(qint64 done, qint64 total)>;

// Finds the usage a coding agent has recorded since the last scan and stores
// it. Scanning is incremental: after the first run it only costs what was
// appended.
class UsageScanner {
  public:
    virtual ~UsageScanner() = default;
    virtual ScanResult scanAll(const ScanProgress &progress = {}) = 0;
    // One record file, when something else already knows which changed.
    virtual ScanResult scanFile(const QString &path) = 0;
};
