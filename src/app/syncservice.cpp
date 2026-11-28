#include "app/syncservice.h"

#include "infra/claude/accounts.h"

ScanResult SyncService::scan(const ScanProgress &progress) { return m_scanner.scanAll(progress); }

void SyncService::scanTranscript(const QString &path) { m_scanner.scanFile(path); }

int SyncService::importReadings() { return m_readings.import(m_source, Accounts::load().primary()); }

int SyncService::importReadingsChangedSince(qint64 &seen) {
    const qint64 changed = m_source.changedAt();
    if (changed == 0 || changed == seen)
        return 0;
    seen = changed;
    return importReadings();
}
