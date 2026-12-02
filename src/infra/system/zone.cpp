#include "infra/system/zone.h"

#include <QDate>
#include <QDateTime>
#include <QTime>
#include <cstdint>

std::int64_t SystemZone::noon(const CivilDate &date) const {
    return QDateTime(QDate(date.year, date.month, date.day), QTime(12, 0), m_zone).toMSecsSinceEpoch();
}
