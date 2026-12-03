#include "infra/time.h"

#include <QDateTime>
#include <cmath>
#include <cstdint>

namespace Times {
namespace {
// Seconds or milliseconds to milliseconds; 0 (unknown) for a number that is
// not finite or too large for a time, instead of converting it out of range.
std::int64_t millis(double v) {
    if (!std::isfinite(v) || std::abs(v) > 1e17)
        return 0;
    return static_cast<std::int64_t>(v < 1e11 ? v * 1000.0 : v);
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
