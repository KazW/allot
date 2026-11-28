#include "infra/system/clock.h"

#include <QDateTime>

qint64 SystemClock::now() const { return QDateTime::currentMSecsSinceEpoch(); }
