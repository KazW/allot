#include "app/syncservice.h"

ScanResult SyncService::scan(const ScanProgress &progress) { return m_scanner.scanAll(progress); }

ScanResult SyncService::refresh(const ScanProgress &progress) {
    const ScanResult result = scan(progress);
    importReadings();
    return result;
}

void SyncService::scanTranscript(const QString &path) { m_scanner.scanFile(path); }

int SyncService::importReadings() { return m_readings.import(m_source, m_accounts.accounts().primary()); }

int SyncService::importReadingsChangedSince(qint64 &seen) {
    const qint64 changed = m_source.changedAt();
    if (changed == 0 || changed == seen)
        return 0;
    seen = changed;
    return importReadings();
}
