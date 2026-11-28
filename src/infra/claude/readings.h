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
    QString source;       // "statusline", "omarchy", or "limit" (a "you've hit your limit" message)
    QString session;      // the Claude Code session it came from, when known
    QString account;      // the account it describes; empty: the session's account at ts
};

namespace Readings {
// Claude Code hands its status line the plan's utilization from the
// rate-limit headers of every API response (rate_limits.five_hour and
// .seven_day, 0.1% resolution), so recording them costs no extra requests.
QVector<Reading> fromStatusLine(const QJsonObject &input, qint64 now);
// Omarchy's Agents panel already polls Anthropic's usage endpoint; its record
// covers the time no Claude Code session is open, when usage from claude.ai
// or another machine still moves the plan.
QVector<Reading> fromOmarchyRecord(const QJsonObject &record, const QString &primary = "main");
// Stores the readings that changed since the last one of their window (or
// are five minutes newer), so an idle status line doesn't flood the table.
int record(Store &store, const QVector<Reading> &readings);
// Records whatever Omarchy's Claude record (Paths::omarchyUsage) holds now,
// for every account it lists.
int importOmarchy(Store &store, const QString &primary = "main");
// "You've hit your weekly limit · resets Dec 1, 10pm (America/Edmonton)"
// pins the window at exactly 100% at that moment, and at 0% when the window
// began. Returns both readings, or none for any other text.
QVector<Reading> fromLimitMessage(const QString &text, qint64 ts, const QString &session);
// When a window resetting at the given text ("Nov 26, 7am", "6:50pm") ends,
// seen from ts, in the named zone.
qint64 parseReset(const QString &when, const QString &zone, qint64 ts);
// Every reading of a window since a time; account is resolved per reading
// by the caller (Reports), so all accounts come back.
QVector<Reading> load(Store &store, const QString &window, qint64 since);
// The window's length in ms.
qint64 windowLength(const QString &window);
// Seconds, milliseconds, or an ISO 8601 string, as ms since epoch.
qint64 parseTime(const QJsonValue &value);
}
