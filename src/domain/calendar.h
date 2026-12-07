#pragma once

#include <cstdint>

// The person's calendar days. The core has no zone database (C++17), so the
// adapter answers from the system's, and a day is never a fixed 24 hours.
class Calendar {
  public:
    Calendar() = default;
    Calendar(const Calendar &) = delete;
    Calendar &operator=(const Calendar &) = delete;
    Calendar(Calendar &&) = delete;
    Calendar &operator=(Calendar &&) = delete;
    virtual ~Calendar() = default;
    // A number for the local day a moment falls on; the next day's is larger.
    [[nodiscard]] virtual std::int64_t dayOf(std::int64_t ms) const = 0;
};
