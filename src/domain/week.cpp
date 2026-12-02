#include "domain/week.h"

#include <QDateTime>
#include <QTime>

namespace Weeks {
Span holding(qint64 phase, qint64 length, qint64 moment) {
    // The first reset after the moment closes the week it is in.
    qint64 ahead = (phase - moment) % length;
    if (ahead <= 0)
        ahead += length;
    const qint64 end = moment + ahead;
    return {end - length, end};
}

Span shifted(const Span &span, qint64 length, int weeks) {
    const qint64 shift = static_cast<qint64>(weeks) * length;
    return {span.start + shift, span.end + shift};
}

qint64 noon(const QDate &date, const QTimeZone &zone) {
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
