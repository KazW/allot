#include "infra/system/calendar.h"

#include <QDate>
#include <QDateTime>

std::int64_t SystemCalendar::dayOf(std::int64_t ms) const {
    return QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(ms), m_zone).date().toJulianDay();
}
