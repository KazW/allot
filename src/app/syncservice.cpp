#include "app/syncservice.h"

#include "domain/contract.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

UsageCursor SyncService::cursor() const { return {m_ledger.offsets(), m_ledger.projectFolders(m_provider.info().id)}; }

// Everything a provider's source finds is stored as that provider's.
BatchSink SyncService::sink(Keying keying) {
    return [this, keying](const ScanBatch &found) {
        // A source leaves the provider to this service, and a provider has an id.
        ALLOT_EXPECT(found.provider.empty() || found.provider == m_provider.info().id);
        ALLOT_EXPECT(!m_provider.info().id.empty());
        ScanBatch batch = found;
        batch.provider = m_provider.info().id;
        for (Reading &reading : batch.readings)
            reading.provider = batch.provider;
        const int stored = m_ledger.commit(batch);
        // What one transcript stored is keyed at once, so a hook that scanned the
        // transcript finds its usage under the key it looks the folder up by.
        if (keying == Keying::AtOnce && m_keys != nullptr && stored > 0) {
            std::vector<std::string> projects;
            projects.reserve(batch.messages.size());
            std::transform(batch.messages.begin(), batch.messages.end(), std::back_inserter(projects),
                           [](const Message &m) { return m.project; });
            std::sort(projects.begin(), projects.end());
            projects.erase(std::unique(projects.begin(), projects.end()), projects.end());
            static_cast<void>(m_keys->keyPaths(projects));
        }
        return stored;
    };
}

ScanResult SyncService::scan(const ScanProgress &progress) {
    UsageCursor at = cursor();
    const ScanResult result = m_provider.usage().scanAll(at, sink(Keying::AfterTheScan), progress);
    // Together, so parents come before what is in them: the disk lists the
    // transcripts in any order.
    if (m_keys != nullptr)
        m_keys->keyAll();
    return result;
}

ScanResult SyncService::refresh(const ScanProgress &progress) {
    const ScanResult result = scan(progress);
    importReadings();
    return result;
}

void SyncService::scanUnit(const std::string &unit) {
    UsageCursor at = cursor();
    m_provider.usage().scanUnit(unit, at, sink(Keying::AtOnce));
}

void SyncService::pollPlan() const { m_provider.plan().refresh(); }

int SyncService::importReadings() {
    return m_readings.import(m_provider.plan(), m_provider.accounts().accounts().primary());
}

int SyncService::importReadingsChangedSince(std::int64_t &seen) {
    const std::int64_t changed = m_provider.plan().changedAt();
    if (changed == 0 || changed == seen)
        return 0;
    seen = changed;
    return importReadings();
}
