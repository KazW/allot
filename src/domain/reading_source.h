#pragma once

#include "domain/reading.h"

#include <QHash>
#include <QString>
#include <QVector>

// Where the plan's official readings come from when no session is talking:
// something that polls the plan's usage on its own.
class ReadingSource {
  public:
    virtual ~ReadingSource() = default;
    // What the source holds now, for every account it lists; a record from
    // before accounts belongs to the primary one.
    [[nodiscard]] virtual QVector<Reading> readings(const QString &primary) const = 0;
    // When the source's record last changed (ms since epoch); 0 when it has none.
    [[nodiscard]] virtual qint64 changedAt() const = 0;
    // When each account's weekly window resets, by account id, straight from
    // the record: the schedule stays right even when its numbers are stale.
    [[nodiscard]] virtual QHash<QString, qint64> weeklyResets() const = 0;
};
