#pragma once

#include "domain/clock.h"

#include <cstdint>

// The system clock.
class SystemClock : public Clock {
  public:
    [[nodiscard]] std::int64_t now() const override;
};
