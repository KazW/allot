#pragma once

#include "domain/clock.h"

// The system clock.
class SystemClock : public Clock {
  public:
    [[nodiscard]] qint64 now() const override;
};
