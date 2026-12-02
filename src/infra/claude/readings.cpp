#include "infra/claude/readings.h"

#include "infra/claude/provider.h"
#include "infra/paths.h"
#include "infra/time.h"
#include "qtstd.h"

#include <QDateTime>
#include <QJsonArray>
#include <QRegularExpression>
#include <QTimeZone>
#include <array>
#include <cstdint>

namespace Readings {
QVector<Reading> fromStatusLine(const QJsonObject &input, std::int64_t now) {
    QVector<Reading> readings;
    const QJsonObject limits = input.value("rate_limits").toObject();
    const std::array<QPair<const char *, const char *>, 2> windows{{{"five_hour", "session"}, {"seven_day", "weekly"}}};
    for (const auto &[key, window] : windows) {
        const QJsonObject w = limits.value(QLatin1String(key)).toObject();
        if (!w.value("used_percentage").isDouble())
            continue;
        readings.append({now,
                         window,
                         w.value("used_percentage").toDouble(),
                         Times::parse(w.value("resets_at")),
                         "statusline",
                         toStd(input.value("session_id").toString()),
                         {},
                         {}});
    }
    return readings;
}

std::int64_t parseReset(const QString &when, const QString &zone, std::int64_t ts) {
    // "Nov 26, 7am", "Dec 1, 10pm", "6:50pm", "7am".
    static const QRegularExpression pattern(R"(^(?:([A-Z][a-z]{2}) (\d{1,2}), )?(\d{1,2})(?::(\d{2}))?(am|pm)$)");
    const auto m = pattern.match(when.trimmed());
    if (!m.hasMatch())
        return 0;
    const QTimeZone tz(zone.toUtf8());
    const QTimeZone where = tz.isValid() ? tz : QTimeZone::systemTimeZone();
    const QDateTime seen = QDateTime::fromMSecsSinceEpoch(ts, where);
    const int hour = (m.captured(3).toInt() % 12) + (m.captured(5) == "pm" ? 12 : 0);
    const QTime time(hour, m.captured(4).toInt());
    QDate date = seen.date();
    if (!m.captured(1).isEmpty()) {
        static const QStringList months{"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        date = QDate(seen.date().year(), static_cast<int>(months.indexOf(m.captured(1))) + 1, m.captured(2).toInt());
        if (date < seen.date().addDays(-1))  // "Jan 2" seen in late December.
            date = date.addYears(1);
    }
    QDateTime reset(date, time, where);
    if (m.captured(1).isEmpty() && reset.toMSecsSinceEpoch() <= ts)
        reset = reset.addDays(1);  // "7am" means the next 7am.
    return reset.toMSecsSinceEpoch();
}

std::vector<Reading> fromLimitMessage(const QString &text, std::int64_t ts, const QString &session) {
    static const QRegularExpression pattern(
        R"(You've hit your (weekly|5-hour|session|Fable) limit · resets (.+?) \(([A-Za-z_/+-]+)\))");
    const auto m = pattern.match(text);
    if (!m.hasMatch())
        return {};
    const QString kind = m.captured(1);
    const QString window = kind == "weekly" ? "weekly" : kind == "Fable" ? "fable" : "session";
    const std::int64_t reset = parseReset(m.captured(2), m.captured(3), ts);
    if (reset <= ts)
        return {};
    static const ProviderInfo claude = ClaudeProvider::describe();
    const WindowSpec *spec = claude.window(toStd(window));
    const std::string stdWindow = toStd(window);
    const std::string stdSession = toStd(session);
    return {
        {reset - (spec ? spec->length : 0), stdWindow, 0, reset, std::string(Sources::LimitHit), stdSession, {}, {}},
        {ts, stdWindow, 100, reset, std::string(Sources::LimitHit), stdSession, {}, {}}};
}
}
