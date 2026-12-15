#pragma once

#include "app/projectkeys.h"
#include "app/readingservice.h"
#include "domain/provider.h"
#include "domain/scan_ledger.h"

#include <cstdint>
#include <string>

// Brings allot's record up to date with what a provider's agent and the
// plan's own polling have written since it last looked.
class SyncService {
  public:
    // With keys, every project path the scans find is given its key.
    SyncService(Provider &provider, ScanLedger &ledger, ReadingService &readings, ProjectKeys *keys = nullptr)
        : m_provider(provider), m_ledger(ledger), m_readings(readings), m_keys(keys) {}

    // Reads the new usage, with progress for a first run that reads gigabytes.
    ScanResult scan(const ScanProgress &progress = {});
    // Reads the new usage and takes in the polled readings: everything a
    // report needs to be current.
    ScanResult refresh(const ScanProgress &progress = {});
    // Reads one unit of the agent's record (a transcript), when its path is
    // already known.
    void scanUnit(const std::string &unit);
    // Asks the plan source to fetch the limits when it must (for the ones that
    // poll a command); the reads below then see them. Only the daemon does
    // this: reports and the hook read what is already there.
    void pollPlan() const;
    // Takes in the plan's readings from the polling source.
    int importReadings();
    // The same, but only when the source's record changed since the time in
    // seen (which is updated), so a long-running caller can poll cheaply.
    int importReadingsChangedSince(std::int64_t &seen);

  private:
    [[nodiscard]] UsageCursor cursor() const;
    // When what a scan stores is given its keys: each batch at once, or all of
    // it by the caller when the scan is done.
    enum class Keying : std::uint8_t { AtOnce, AfterTheScan };
    [[nodiscard]] BatchSink sink(Keying keying);

    Provider &m_provider;
    ScanLedger &m_ledger;
    ReadingService &m_readings;
    ProjectKeys *m_keys;
};
