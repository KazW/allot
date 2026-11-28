#pragma once

#include <QString>
#include <QtGlobal>

namespace Windows {
// A limit window's length in ms.
inline qint64 length(const QString &window) { return window == "session" ? 5LL * 3600 * 1000 : 7LL * 24 * 3600 * 1000; }
}
