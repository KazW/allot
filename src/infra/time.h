#pragma once

#include <QJsonValue>
#include <QtGlobal>
#include <cstdint>

namespace Times {
// Seconds, milliseconds, or an ISO 8601 string, as ms since epoch; 0 when
// the value is none of them.
std::int64_t parse(const QJsonValue &value);
}
