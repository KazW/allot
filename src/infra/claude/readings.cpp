#include "infra/claude/readings.h"

#include "infra/paths.h"
#include "infra/sqlite/store.h"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSqlQuery>
#include <QTimeZone>
#include <array>

namespace Readings {
qint64 windowLength(const QString &window) { return window == "session" ? 5LL * 3600 * 1000 : 7LL * 24 * 3600 * 1000; }

qint64 parseTime(const QJsonValue &value) {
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

QVector<Reading> fromStatusLine(const QJsonObject &input, qint64 now) {
    QVector<Reading> readings;
    const QJsonObject limits = input.value("rate_limits").toObject();
    const std::array<QPair<const char *, const char *>, 2> windows{{{"five_hour", "session"}, {"seven_day", "weekly"}}};
    for (const auto &[key, window] : windows) {
        const QJsonObject w = limits.value(QLatin1String(key)).toObject();
        if (!w.value("used_percentage").isDouble())
            continue;
        readings.append({now,
                         QLatin1String(window),
                         w.value("used_percentage").toDouble(),
                         parseTime(w.value("resets_at")),
                         "statusline",
                         input.value("session_id").toString(),
                         {}});
    }
    return readings;
}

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
        const qint64 resets = parseTime(limit.value("resetsAt"));
        if (resets <= 0)
            continue;  // A paused or unknown window says nothing about this one.
        readings.append({fetched, window, percent, resets, "omarchy", {}, account});
    }
    return readings;
}
}

QVector<Reading> fromOmarchyRecord(const QJsonObject &record, const QString &primary) {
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

qint64 parseReset(const QString &when, const QString &zone, qint64 ts) {
    // "Nov 26, 7am", "Dec 1, 10pm", "6:50pm", "7am".
    static const QRegularExpression pattern(R"(^(?:([A-Z][a-z]{2}) (\d{1,2}), )?(\d{1,2})(?::(\d{2}))?(am|pm)$)");
    const auto m = pattern.match(when.trimmed());
    if (!m.hasMatch())
        return 0;
    const QTimeZone tz(zone.toUtf8());
    const QTimeZone where = tz.isValid() ? tz : QTimeZone::systemTimeZone();
    const QDateTime seen = QDateTime::fromMSecsSinceEpoch(ts, where);
    const int hour = (m.captured(3).toInt() % 12) + (m.captured(5) == "pm" ? 12 : 0);
    const QTime time(hour, m.captured(4).toInt());
    QDate date = seen.date();
    if (!m.captured(1).isEmpty()) {
        static const QStringList months{"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        date = QDate(seen.date().year(), static_cast<int>(months.indexOf(m.captured(1))) + 1, m.captured(2).toInt());
        if (date < seen.date().addDays(-1))  // "Jan 2" seen in late December.
            date = date.addYears(1);
    }
    QDateTime reset(date, time, where);
    if (m.captured(1).isEmpty() && reset.toMSecsSinceEpoch() <= ts)
        reset = reset.addDays(1);  // "7am" means the next 7am.
    return reset.toMSecsSinceEpoch();
}

QVector<Reading> fromLimitMessage(const QString &text, qint64 ts, const QString &session) {
    static const QRegularExpression pattern(
        R"(You've hit your (weekly|5-hour|session|Fable) limit · resets (.+?) \(([A-Za-z_/+-]+)\))");
    const auto m = pattern.match(text);
    if (!m.hasMatch())
        return {};
    const QString kind = m.captured(1);
    const QString window = kind == "weekly" ? "weekly" : kind == "Fable" ? "fable" : "session";
    const qint64 reset = parseReset(m.captured(2), m.captured(3), ts);
    if (reset <= ts)
        return {};
    return {{reset - windowLength(window), window, 0, reset, "limit", session, {}},
            {ts, window, 100, reset, "limit", session, {}}};
}

int record(Store &store, const QVector<Reading> &readings) {
    int written = 0;
    for (const auto &r : readings) {
        // Polled sources repeat themselves; only a change (or five minutes)
        // is worth a row.
        if (r.source != "limit") {
            QSqlQuery last(store.db());
            last.prepare("SELECT ts, percent, resets_at FROM readings WHERE window = ? AND source = ?"
                         " AND IFNULL(account, '') = ? AND IFNULL(session, '') = ? ORDER BY ts DESC LIMIT 1");
            last.addBindValue(r.window);
            last.addBindValue(r.source);
            // An empty QString binds as NULL, which never equals ''.
            last.addBindValue(r.account.isEmpty() ? QStringLiteral("") : r.account);
            last.addBindValue(r.session.isEmpty() ? QStringLiteral("") : r.session);
            if (last.exec() && last.next()) {
                const bool same = qAbs(last.value(1).toDouble() - r.percent) < 1e-9
                                  && qAbs(last.value(2).toLongLong() - r.resetsAt) < 120000;
                if (r.ts <= last.value(0).toLongLong() || (same && r.ts - last.value(0).toLongLong() < 5LL * 60 * 1000))
                    continue;
            }
        }
        QSqlQuery q(store.db());
        q.prepare("INSERT OR IGNORE INTO readings(ts, source, window, percent, resets_at, session, account)"
                  " VALUES(?, ?, ?, ?, ?, ?, ?)");
        q.addBindValue(r.ts);
        q.addBindValue(r.source);
        q.addBindValue(r.window);
        q.addBindValue(r.percent);
        q.addBindValue(r.resetsAt);
        q.addBindValue(r.session.isEmpty() ? QVariant() : QVariant(r.session));
        q.addBindValue(r.account.isEmpty() ? QVariant() : QVariant(r.account));
        if (q.exec() && q.numRowsAffected() > 0)
            ++written;
    }
    return written;
}

QVector<Reading> load(Store &store, const QString &window, qint64 since) {
    QVector<Reading> readings;
    QSqlQuery q(store.db());
    q.prepare("SELECT ts, percent, resets_at, source, IFNULL(session, ''), IFNULL(account, '') FROM readings"
              " WHERE window = ? AND ts >= ? ORDER BY ts");
    q.addBindValue(window);
    q.addBindValue(since);
    if (!q.exec())
        return readings;
    while (q.next())
        readings.append({q.value(0).toLongLong(), window, q.value(1).toDouble(), q.value(2).toLongLong(),
                         q.value(3).toString(), q.value(4).toString(), q.value(5).toString()});
    return readings;
}

int importOmarchy(Store &store, const QString &primary) {
    QFile file(Paths::omarchyUsage());
    if (!file.open(QIODevice::ReadOnly))
        return 0;
    return record(store, fromOmarchyRecord(QJsonDocument::fromJson(file.readAll()).object(), primary));
}
}
