#pragma once

#include <QJsonValue>
#include <QtGlobal>

namespace Times {
// Seconds, milliseconds, or an ISO 8601 string, as ms since epoch; 0 when
// the value is none of them.
qint64 parse(const QJsonValue &value);
}
