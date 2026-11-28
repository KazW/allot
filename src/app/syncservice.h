#pragma once

#include "app/readingservice.h"
#include "domain/account_source.h"
#include "domain/reading_source.h"
#include "domain/usage_scanner.h"

#include <QString>

// Brings allot's record up to date with what the agents and the plan's own
// polling have written since it last looked.
class SyncService {
  public:
    SyncService(UsageScanner &scanner, ReadingService &readings, const ReadingSource &source,
                const AccountSource &accounts)
        : m_scanner(scanner), m_readings(readings), m_source(source), m_accounts(accounts) {}

    // Reads the new usage, with progress for a first run that reads gigabytes.
    ScanResult scan(const ScanProgress &progress = {});
    // Reads the new usage and takes in the polled readings: everything a
    // report needs to be current.
    ScanResult refresh(const ScanProgress &progress = {});
    // Reads one transcript, when its path is already known.
    void scanTranscript(const QString &path);
    // Takes in the plan's readings from the polling source.
    int importReadings();
    // The same, but only when the source's record changed since the time in
    // seen (which is updated), so a long-running caller can poll cheaply.
    int importReadingsChangedSince(qint64 &seen);

  private:
    UsageScanner &m_scanner;
    ReadingService &m_readings;
    const ReadingSource &m_source;
    const AccountSource &m_accounts;
};
