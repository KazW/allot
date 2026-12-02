#pragma once

#include "domain/reading.h"
#include "domain/usage.h"

#include <QHash>
#include <QString>
#include <QVector>
#include <cstdint>

// A folder of a provider's records belongs to a project path, learned from the
// working directory the transcripts name.
struct ProjectLink {
    QString folder;
    QString path;
    QString provisional;  // what rows read before the path was known call the project
};

// What one scan of one transcript file found, to be stored together.
struct ScanBatch {
    QString provider;  // whose usage this is; the sync service sets it
    QString path;
    std::int64_t size = 0;    // the file's size when it was read
    std::int64_t offset = 0;  // how far it has been read now
    QVector<ProjectLink> projects;
    QVector<Message> messages;
    QVector<Reading> readings;  // limit hits the transcript recorded
};

// The bookkeeping of reading transcripts incrementally: how far each file has
// been read and which project each folder is.
class ScanLedger {
  public:
    virtual ~ScanLedger() = default;
    // How far a file has been read; 0 when never.
    [[nodiscard]] virtual std::int64_t offset(const QString &path) const = 0;
    [[nodiscard]] virtual QHash<QString, std::int64_t> offsets() const = 0;
    [[nodiscard]] virtual QHash<QString, QString> projectFolders(const QString &provider) const = 0;
    // Stores the batch in one step and returns how many responses were stored.
    // All or nothing: when any write fails nothing is kept (the file stays
    // unread past where it was) and the result is negative.
    virtual int commit(const ScanBatch &batch) = 0;
};
