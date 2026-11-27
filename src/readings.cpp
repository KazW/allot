#include "readings.h"

#include "paths.h"
#include "store.h"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlQuery>

namespace Readings {
qint64 windowLength(const QString &window) {
    return window == "session" ? 5LL * 3600 * 1000 : 7LL * 24 * 3600 * 1000;
}

qint64 parseTime(const QJsonValue &value) {
    if (value.isDouble()) {
        const double v = value.toDouble();
        return qint64(v < 1e11 ? v * 1000.0 : v);
    }
    const QString s = value.toString().trimmed();
    bool number = false;
    const double v = s.toDouble(&number);
    if (number)
        return qint64(v < 1e11 ? v * 1000.0 : v);
    const QDateTime t = QDateTime::fromString(s, Qt::ISODateWithMs);
    return t.isValid() ? t.toMSecsSinceEpoch() : 0;
}

QVector<Reading> fromStatusLine(const QJsonObject &input, qint64 now) {
    QVector<Reading> readings;
    const QJsonObject limits = input.value("rate_limits").toObject();
    const QPair<const char *, const char *> windows[] = {{"five_hour", "session"}, {"seven_day", "weekly"}};
    for (const auto &[key, window] : windows) {
        const QJsonObject w = limits.value(QLatin1String(key)).toObject();
        if (!w.value("used_percentage").isDouble())
            continue;
        readings.append({now, QLatin1String(window), w.value("used_percentage").toDouble(),
                         parseTime(w.value("resets_at")), "statusline"});
    }
    return readings;
}

QVector<Reading> fromOmarchyRecord(const QJsonObject &record) {
    QVector<Reading> readings;
    const qint64 fetched = qint64(record.value("limitsFetchedAt").toDouble());
    if (fetched <= 0 || record.value("limitsStale").toBool())
        return readings;
    for (const auto &value : record.value("limits").toArray()) {
        const QJsonObject limit = value.toObject();
        const QString label = limit.value("label").toString();
        // Omarchy's percent is a fraction of the limit (0.89 is 89%).
        const double percent = limit.value("percent").toDouble(-1) * 100.0;
        if (percent < 0)
            continue;
        QString window;
        // Fable has its own weekly allowance on top of the plan's, and Fable
        // work drains it quickly, so it's a window of its own.
        if (label.startsWith("Session"))
            window = "session";
        else if (label.startsWith("Weekly"))
            window = "weekly";
        else if (label.startsWith("Fable"))
            window = "fable";
        else
            continue;
        readings.append({fetched, window, percent, parseTime(limit.value("resetsAt")), "omarchy"});
    }
    return readings;
}

int record(Store &store, const QVector<Reading> &readings) {
    int written = 0;
    for (const auto &r : readings) {
        QSqlQuery last(store.db());
        last.prepare("SELECT ts, percent, resets_at FROM readings WHERE window = ? AND source = ? ORDER BY ts DESC LIMIT 1");
        last.addBindValue(r.window);
        last.addBindValue(r.source);
        if (last.exec() && last.next()) {
            const bool same = qAbs(last.value(1).toDouble() - r.percent) < 1e-9
                           && qAbs(last.value(2).toLongLong() - r.resetsAt) < 120000;
            if (r.ts <= last.value(0).toLongLong() || (same && r.ts - last.value(0).toLongLong() < 5 * 60 * 1000))
                continue;
        }
        QSqlQuery q(store.db());
        q.prepare("INSERT OR IGNORE INTO readings(ts, source, window, percent, resets_at) VALUES(?, ?, ?, ?, ?)");
        q.addBindValue(r.ts);
        q.addBindValue(r.source);
        q.addBindValue(r.window);
        q.addBindValue(r.percent);
        q.addBindValue(r.resetsAt);
        if (q.exec() && q.numRowsAffected() > 0)
            ++written;
    }
    return written;
}

QVector<Reading> load(Store &store, const QString &window, qint64 since) {
    QVector<Reading> readings;
    QSqlQuery q(store.db());
    q.prepare("SELECT ts, percent, resets_at, source FROM readings WHERE window = ? AND ts >= ? ORDER BY ts");
    q.addBindValue(window);
    q.addBindValue(since);
    if (!q.exec())
        return readings;
    while (q.next())
        readings.append({q.value(0).toLongLong(), window, q.value(1).toDouble(), q.value(2).toLongLong(),
                         q.value(3).toString()});
    return readings;
}

int importOmarchy(Store &store) {
    QFile file(Paths::omarchyUsage());
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    return record(store, fromOmarchyRecord(QJsonDocument::fromJson(file.readAll()).object()));
}
}
