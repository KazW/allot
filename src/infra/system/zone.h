#pragma once

#include "domain/week.h"

#include <QTimeZone>
#include <cstdint>

// A time zone from the system's tz database (Qt's), so offsets and the rule
// changes in them (daylight saving, a zone changing its standard time) are
// the database's, never a fixed offset.
class SystemZone : public Zone {
  public:
    SystemZone() : m_zone(QTimeZone::systemTimeZone()) {}
    explicit SystemZone(QTimeZone zone) : m_zone(std::move(zone)) {}
    [[nodiscard]] std::int64_t noon(const CivilDate &date) const override;

  private:
    QTimeZone m_zone;
};
