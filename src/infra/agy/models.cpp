#include "infra/agy/models.h"

#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QtLogging>
#include <algorithm>
#include <array>

namespace {
bool isEffort(const QString &word) {
    static constexpr std::array<QLatin1StringView, 6> efforts{QLatin1StringView("minimal"), QLatin1StringView("low"),
                                                              QLatin1StringView("medium"),  QLatin1StringView("high"),
                                                              QLatin1StringView("xhigh"),   QLatin1StringView("max")};
    return std::any_of(efforts.cbegin(), efforts.cend(), [&word](QLatin1StringView effort) { return word == effort; });
}

// The words of an id after its vendor, with the effort and the version numbers
// taken off: "claude-opus-5-5-medium" is {"opus"}.
QStringList words(const QString &model) {
    QStringList parts = model.split('-', Qt::SkipEmptyParts);
    if (!parts.isEmpty())
        parts.removeFirst();
    if (!parts.isEmpty() && isEffort(parts.last()))
        parts.removeLast();
    static const QRegularExpression number("^[0-9][0-9.]*$");
    parts.erase(std::remove_if(parts.begin(), parts.end(), [](const QString &w) { return number.match(w).hasMatch(); }),
                parts.end());
    return parts;
}

// A group nobody has met is worth a line in the log, once.
QString other(const QString &model) {
    static QMutex lock;
    static QSet<QString> told;
    const QMutexLocker locker(&lock);
    if (!told.contains(model)) {
        told.insert(model);
        qWarning("allot: agy model %s is in no known quota group; no window counts it", qPrintable(model));
    }
    return "other-" + model;
}
}

namespace AgyModels {
QString family(const QString &model) {
    const QString id = model.toLower();
    const QStringList rest = words(id);
    if (id.startsWith("gemini-")) {
        if (id.contains("orchestrator"))
            return "gemini-orchestrator";
        return rest.isEmpty() ? QStringLiteral("gemini") : "gemini-" + rest.first();
    }
    if (id.startsWith("claude-") || id.startsWith("gpt-"))
        return rest.isEmpty() ? QStringLiteral("3p-") + id.section('-', 0, 0) : "3p-" + rest.first();
    return other(id);
}

QString group(const QString &name) {
    if (name.startsWith("gemini"))
        return "gemini";
    return name.startsWith("3p-") ? QStringLiteral("3p") : QString();
}
}
