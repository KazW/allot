#include "infra/system/clock.h"

#include <QDateTime>
#include <cstdint>

std::int64_t SystemClock::now() const { return QDateTime::currentMSecsSinceEpoch(); }
