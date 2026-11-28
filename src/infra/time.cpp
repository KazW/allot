#include "infra/time.h"

#include <QDateTime>

namespace Times {
qint64 parse(const QJsonValue &value) {
    if (value.isDouble()) {
        const double v = value.toDouble();
        return static_cast<qint64>(v < 1e11 ? v * 1000.0 : v);
    }
    const QString s = value.toString().trimmed();
    bool number = false;
    const double v = s.toDouble(&number);
    if (number)
        return static_cast<qint64>(v < 1e11 ? v * 1000.0 : v);
    const QDateTime t = QDateTime::fromString(s, Qt::ISODateWithMs);
    return t.isValid() ? t.toMSecsSinceEpoch() : 0;
}
}
