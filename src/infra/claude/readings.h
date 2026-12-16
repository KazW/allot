#pragma once

#include "domain/reading.h"

#include <QJsonObject>
#include <QString>
#include <QVector>
#include <cstdint>
#include <string>
#include <vector>

namespace Readings {
// Claude Code hands its status line the plan's utilization from the
// rate-limit headers of every API response (rate_limits.five_hour and
// .seven_day, 0.1% resolution), so recording them costs no extra requests.
QVector<Reading> fromStatusLine(const QJsonObject &input, std::int64_t now);
// "You've hit your weekly limit · resets Dec 1, 10pm (America/Edmonton)"
// pins the window at exactly 100% at that moment, and at 0% when the window
// began. Returns both readings, or none for any other text.
std::vector<Reading> fromLimitMessage(const std::string &text, std::int64_t ts, const std::string &session);
// When a window resetting at the given text ("Nov 26, 7am", "6:50pm") ends,
// seen from ts, in the named zone.
std::int64_t parseReset(const QString &when, const QString &zone, std::int64_t ts);
}
