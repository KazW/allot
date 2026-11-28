#include "app/syncservice.h"

UsageCursor SyncService::cursor() const { return {m_ledger.offsets(), m_ledger.projectFolders()}; }

BatchSink SyncService::sink() {
    return [this](const ScanBatch &batch) { return m_ledger.commit(batch); };
}

ScanResult SyncService::scan(const ScanProgress &progress) {
    UsageCursor at = cursor();
    return m_provider.usage().scanAll(at, sink(), progress);
}

ScanResult SyncService::refresh(const ScanProgress &progress) {
    const ScanResult result = scan(progress);
    importReadings();
    return result;
}

void SyncService::scanUnit(const QString &unit) {
    UsageCursor at = cursor();
    m_provider.usage().scanUnit(unit, at, sink());
}

int SyncService::importReadings() {
    return m_readings.import(m_provider.plan(), m_provider.accounts().accounts().primary());
}

int SyncService::importReadingsChangedSince(qint64 &seen) {
    const qint64 changed = m_provider.plan().changedAt();
    if (changed == 0 || changed == seen)
        return 0;
    seen = changed;
    return importReadings();
}
