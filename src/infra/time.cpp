#include "infra/time.h"

#include <QDateTime>
#include <cmath>
#include <cstdint>

namespace Times {
namespace {
// Seconds or milliseconds to milliseconds; 0 (unknown) when the result is not
// finite or doesn't fit an int64 (checked after the scaling, so a value just
// under the seconds/milliseconds cut-off can't overflow either).
std::int64_t millis(double v) {
    const double ms = v < 1e11 ? v * 1000.0 : v;
    if (!std::isfinite(ms) || std::abs(ms) > 9.2e18)
        return 0;
    return static_cast<std::int64_t>(ms);
}
}  // namespace

std::int64_t parse(const QJsonValue &value) {
    if (value.isDouble())
        return millis(value.toDouble());
    const QString s = value.toString().trimmed();
    bool number = false;
    const double v = s.toDouble(&number);
    if (number)
        return millis(v);
    const QDateTime t = QDateTime::fromString(s, Qt::ISODateWithMs);
    return t.isValid() ? t.toMSecsSinceEpoch() : 0;
}
}
