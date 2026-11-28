#pragma once

#include "domain/reading_source.h"

#include <QJsonObject>

// Omarchy's Agents panel already polls Anthropic's usage endpoint; its record
// (Paths::omarchyUsage) covers the time no Claude Code session is open, when
// usage from claude.ai or another machine still moves the plan.
class OmarchyUsage : public ReadingSource {
  public:
    [[nodiscard]] QVector<Reading> readings(const QString &primary) const override;
    [[nodiscard]] qint64 changedAt() const override;
    [[nodiscard]] QHash<QString, qint64> weeklyResets() const override;

    // The readings in a record; one from before accounts lists a single
    // account at the top level, which is the primary one.
    static QVector<Reading> fromRecord(const QJsonObject &record, const QString &primary = "main");
};
