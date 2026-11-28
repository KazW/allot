#include "infra/claude/plan.h"

#include "infra/claude/paths.h"
#include "infra/time.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

namespace {
QVector<Reading> limitsOf(const QJsonArray &limits, qint64 fetched, const QString &account) {
    QVector<Reading> readings;
    for (const auto &value : limits) {
        const QJsonObject limit = value.toObject();
        const QString label = limit.value("label").toString();
        // Omarchy's percent is a fraction of the limit (0.89 is 89%).
        const double percent = limit.value("percent").toDouble(-1) * 100.0;
        if (percent < 0)
            continue;
        // Fable has its own weekly allowance on top of the plan's, and Fable
        // work drains it quickly, so it's a window of its own.
        QString window;
        if (label.startsWith("Session"))
            window = "session";
        else if (label.startsWith("Weekly"))
            window = "weekly";
        else if (label.startsWith("Fable"))
            window = "fable";
        else
            continue;
        const qint64 resets = Times::parse(limit.value("resetsAt"));
        if (resets <= 0)
            continue;  // A paused or unknown window says nothing about this one.
        readings.append({fetched, window, percent, resets, "omarchy", {}, account, {}});
    }
    return readings;
}
}

QVector<Reading> ClaudePlan::fromRecord(const QJsonObject &record, const QString &primary) {
    // Each account the switcher knows has its own limits; a record from
    // before accounts lists only the one account at the top level.
    const QJsonArray accounts = record.value("accounts").toArray();
    if (accounts.isEmpty()) {
        const qint64 fetched = static_cast<qint64>(record.value("limitsFetchedAt").toDouble());
        if (fetched <= 0 || record.value("limitsStale").toBool())
            return {};
        return limitsOf(record.value("limits").toArray(), fetched, primary);
    }
    QVector<Reading> readings;
    for (const auto &value : accounts) {
        const QJsonObject a = value.toObject();
        const qint64 fetched = static_cast<qint64>(a.value("fetchedAt").toDouble());
        if (fetched <= 0 || a.value("stale").toBool())
            continue;
        readings += limitsOf(a.value("limits").toArray(), fetched, a.value("id").toString());
    }
    return readings;
}

QVector<Reading> ClaudePlan::readings(const QString &primary) const {
    QFile file(ClaudePaths::omarchyUsage());
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return fromRecord(QJsonDocument::fromJson(file.readAll()).object(), primary);
}

qint64 ClaudePlan::changedAt() const {
    const QFileInfo file(ClaudePaths::omarchyUsage());
    return file.exists() ? file.lastModified().toMSecsSinceEpoch() : 0;
}

QHash<QString, qint64> ClaudePlan::scheduleResets() const {
    QHash<QString, qint64> resets;
    QFile record(ClaudePaths::omarchyUsage());
    if (!record.open(QIODevice::ReadOnly))
        return resets;
    for (const auto &value : QJsonDocument::fromJson(record.readAll()).object().value("accounts").toArray()) {
        const QJsonObject a = value.toObject();
        for (const auto &limit : a.value("limits").toArray())
            if (limit.toObject().value("label").toString().startsWith("Weekly")) {
                const qint64 reset = Times::parse(limit.toObject().value("resetsAt"));
                if (reset > 0 && !resets.contains(a.value("id").toString()))
                    resets.insert(a.value("id").toString(), reset);
            }
    }
    return resets;
}
