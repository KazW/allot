#pragma once

#include <cstdint>

// The time, so the services that depend on it can be tested at any moment.
class Clock {
  public:
    Clock() = default;
    Clock(const Clock &) = delete;
    Clock &operator=(const Clock &) = delete;
    Clock(Clock &&) = delete;
    Clock &operator=(Clock &&) = delete;
    virtual ~Clock() = default;
    // ms since epoch.
    [[nodiscard]] virtual std::int64_t now() const = 0;
};
