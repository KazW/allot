#include "app/syncservice.h"

#include "domain/contract.h"

#include <cstdint>
#include <string>

UsageCursor SyncService::cursor() const { return {m_ledger.offsets(), m_ledger.projectFolders(m_provider.info().id)}; }

// Everything a provider's source finds is stored as that provider's.
BatchSink SyncService::sink() {
    return [this](const ScanBatch &found) {
        // A source leaves the provider to this service, and a provider has an id.
        ALLOT_EXPECT(found.provider.empty() || found.provider == m_provider.info().id);
        ALLOT_EXPECT(!m_provider.info().id.empty());
        ScanBatch batch = found;
        batch.provider = m_provider.info().id;
        for (Reading &reading : batch.readings)
            reading.provider = batch.provider;
        return m_ledger.commit(batch);
    };
}

ScanResult SyncService::scan(const ScanProgress &progress) {
    UsageCursor at = cursor();
    const ScanResult result = m_provider.usage().scanAll(at, sink(), progress);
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
    m_provider.usage().scanUnit(unit, at, sink());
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
