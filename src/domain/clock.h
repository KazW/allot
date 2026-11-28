#pragma once

#include <QtGlobal>

// The time, so the services that depend on it can be tested at any moment.
class Clock {
  public:
    virtual ~Clock() = default;
    // ms since epoch.
    [[nodiscard]] virtual qint64 now() const = 0;
};
