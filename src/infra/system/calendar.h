#pragma once

#include "domain/calendar.h"

#include <QTimeZone>
#include <cstdint>

// The calendar of the system's time zone database (Qt's), so a day's start and
// length follow the zone's rules (daylight saving, a zone changing its
// standard time), never a fixed offset.
class SystemCalendar : public Calendar {
  public:
    SystemCalendar() : m_zone(QTimeZone::systemTimeZone()) {}
    explicit SystemCalendar(QTimeZone zone) : m_zone(std::move(zone)) {}
    [[nodiscard]] std::int64_t dayOf(std::int64_t ms) const override;

  private:
    QTimeZone m_zone;
};
