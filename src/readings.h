#pragma once

#include <QJsonObject>
#include <QString>
#include <QVector>

class Store;

// The plan's official utilization of one limit window at one moment.
struct Reading {
    qint64 ts = 0;        // ms since epoch
    QString window;       // "session" (5 hours), "weekly" (7 days), or "fable" (Fable's own 7-day allowance)
    double percent = 0;   // 0-100
    qint64 resetsAt = 0;  // ms since epoch
    QString source;       // "statusline" or "omarchy"
};

namespace Readings {
// Claude Code hands its status line the plan's utilization from the
// rate-limit headers of every API response (rate_limits.five_hour and
// .seven_day, 0.1% resolution), so recording them costs no extra requests.
QVector<Reading> fromStatusLine(const QJsonObject &input, qint64 now);
// Omarchy's Agents panel already polls Anthropic's usage endpoint; its record
// covers the time no Claude Code session is open, when usage from claude.ai
// or another machine still moves the plan.
QVector<Reading> fromOmarchyRecord(const QJsonObject &record);
// Stores the readings that changed since the last one of their window (or
// are five minutes newer), so an idle status line doesn't flood the table.
int record(Store &store, const QVector<Reading> &readings);
// Records whatever Omarchy's Claude record (Paths::omarchyUsage) holds now.
int importOmarchy(Store &store);
QVector<Reading> load(Store &store, const QString &window, qint64 since);
// The window's length in ms.
qint64 windowLength(const QString &window);
// Seconds, milliseconds, or an ISO 8601 string, as ms since epoch.
qint64 parseTime(const QJsonValue &value);
}
