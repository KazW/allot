#include "domain/week.h"

#include <QDateTime>
#include <QTime>
#include <cstdint>

namespace Weeks {
Span holding(std::int64_t phase, std::int64_t length, std::int64_t moment) {
    // The first reset after the moment closes the week it is in.
    std::int64_t ahead = (phase - moment) % length;
    if (ahead <= 0)
        ahead += length;
    const std::int64_t end = moment + ahead;
    return {end - length, end};
}

Span shifted(const Span &span, std::int64_t length, int weeks) {
    const std::int64_t shift = static_cast<std::int64_t>(weeks) * length;
    return {span.start + shift, span.end + shift};
}

std::int64_t noon(const QDate &date, const QTimeZone &zone) {
    return QDateTime(date, QTime(12, 0), zone).toMSecsSinceEpoch();
}

std::optional<WeekRequest> parse(const QString &text, const QTimeZone &zone) {
    bool isNumber = false;
    const int steps = text.toInt(&isNumber);
    if (isNumber) {
        if (steps > 0)
            return std::nullopt;
        return WeekRequest{steps, 0};
    }
    const QDate date = QDate::fromString(text, Qt::ISODate);
    if (!date.isValid())
        return std::nullopt;
    return WeekRequest{0, noon(date, zone)};
}
}
