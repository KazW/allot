#include "infra/http/hubjson.h"

#include "qtstd.h"
#include "reportjson.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonValue>
#include <algorithm>
#include <iterator>
#include <optional>

namespace {
std::string text(const QJsonObject &o, const char *key) { return toStd(o.value(key).toString()); }
std::int64_t integer(const QJsonObject &o, const char *key) { return o.value(key).toInteger(-1); }
std::optional<std::string> optionalText(const QJsonObject &o, const char *key) {
    const QJsonValue v = o.value(key);
    return v.isString() ? std::optional<std::string>(toStd(v.toString())) : std::nullopt;
}
void putOptional(QJsonObject &o, const char *key, const std::optional<std::string> &value) {
    if (value)
        o.insert(key, toQt(*value));
}

PushedMessage readMessage(const QJsonObject &o) {
    PushedMessage pushed;
    pushed.provider = text(o, "provider");
    Message &m = pushed.message;
    m.id = text(o, "id");
    m.ts = integer(o, "ts");
    m.project = text(o, "project");
    m.session = optionalText(o, "session");
    m.model = optionalText(o, "model");
    m.family = optionalText(o, "family");
    m.tokens.input = std::max<std::int64_t>(0, integer(o, "input"));
    m.tokens.output = std::max<std::int64_t>(0, integer(o, "output"));
    m.tokens.cacheWrite5m = std::max<std::int64_t>(0, integer(o, "cw5m"));
    m.tokens.cacheWrite1h = std::max<std::int64_t>(0, integer(o, "cw1h"));
    m.tokens.cacheRead = std::max<std::int64_t>(0, integer(o, "cr"));
    return pushed;
}

QJsonObject messageJson(const PushedMessage &pushed) {
    const Message &m = pushed.message;
    QJsonObject o{{"provider", toQt(pushed.provider)},
                  {"id", toQt(m.id)},
                  {"ts", static_cast<qint64>(m.ts)},
                  {"project", toQt(m.project)},
                  {"input", static_cast<qint64>(m.tokens.input)},
                  {"output", static_cast<qint64>(m.tokens.output)},
                  {"cw5m", static_cast<qint64>(m.tokens.cacheWrite5m)},
                  {"cw1h", static_cast<qint64>(m.tokens.cacheWrite1h)},
                  {"cr", static_cast<qint64>(m.tokens.cacheRead)}};
    putOptional(o, "session", m.session);
    putOptional(o, "model", m.model);
    putOptional(o, "family", m.family);
    return o;
}

Reading readReading(const QJsonObject &o) {
    Reading r;
    r.provider = text(o, "provider");
    r.ts = integer(o, "ts");
    r.source = text(o, "source");
    r.window = text(o, "window");
    r.percent = o.value("percent").toDouble(-1);
    r.resetsAt = std::max<std::int64_t>(0, integer(o, "resetsAt"));
    r.session = text(o, "session");
    r.account = text(o, "account");
    return r;
}

QJsonObject readingJson(const Reading &r) {
    return {{"provider", toQt(r.provider)}, {"ts", static_cast<qint64>(r.ts)},
            {"source", toQt(r.source)},     {"window", toQt(r.window)},
            {"percent", r.percent},         {"resetsAt", static_cast<qint64>(r.resetsAt)},
            {"session", toQt(r.session)},   {"account", toQt(r.account)}};
}

SessionAccount readSession(const QJsonObject &o) {
    return {text(o, "session"), text(o, "account"), integer(o, "since"), text(o, "provider")};
}

QJsonObject sessionJson(const SessionAccount &s) {
    return {{"provider", toQt(s.provider)},
            {"session", toQt(s.session)},
            {"account", toQt(s.account)},
            {"since", static_cast<qint64>(s.since)}};
}

template <typename T, typename Read> std::vector<T> readAll(const QJsonValue &value, Read read) {
    std::vector<T> items;
    const QJsonArray array = value.toArray();
    items.reserve(static_cast<std::size_t>(array.size()));
    std::transform(array.begin(), array.end(), std::back_inserter(items),
                   [&read](const QJsonValue &item) { return read(item.toObject()); });
    return items;
}

template <typename T, typename Write> QJsonArray writeAll(const std::vector<T> &items, Write write) {
    QJsonArray array;
    for (const T &item : items)
        array.append(write(item));
    return array;
}
}  // namespace

bool readBatch(const QJsonObject &json, IngestBatch *batch, QString *error) {
    for (const char *list : {"messages", "readings", "sessions"})
        if (json.contains(list) && !json.value(list).isArray()) {
            *error = QStringLiteral("\"%1\" must be an array").arg(QLatin1String(list));
            return false;
        }
    batch->machine = text(json, "machine");
    batch->messages = readAll<PushedMessage>(json.value("messages"), readMessage);
    batch->readings = readAll<Reading>(json.value("readings"), readReading);
    batch->sessions = readAll<SessionAccount>(json.value("sessions"), readSession);
    return true;
}

QJsonObject batchJson(const IngestBatch &batch) {
    return {{"machine", toQt(batch.machine)},
            {"messages", writeAll(batch.messages, messageJson)},
            {"readings", writeAll(batch.readings, readingJson)},
            {"sessions", writeAll(batch.sessions, sessionJson)}};
}

QJsonObject countJson(IngestCount count) {
    return {{"messages", count.messages},
            {"readings", count.readings},
            {"sessions", count.sessions},
            {"refused", count.refused}};
}

QJsonObject poolsJson(const HubService::PoolsAnswer &answer) {
    QJsonArray pools;
    for (const Pool &pool : answer.pools) {
        QJsonArray windows;
        for (const PoolWindow &w : pool.windows)
            windows.append(QJsonObject{{"window", toQt(w.window)},
                                       {"percent", w.percent},
                                       {"resetsAt", static_cast<qint64>(w.resetsAt)},
                                       {"at", static_cast<qint64>(w.at)}});
        pools.append(QJsonObject{{"id", toQt(pool.id)},
                                 {"provider", toQt(pool.provider)},
                                 {"account", toQt(pool.account)},
                                 {"headroom", pool.headroom},
                                 {"tightest", toQt(pool.tightest)},
                                 {"updatedAt", static_cast<qint64>(pool.updatedAt)},
                                 {"fresh", pool.fresh},
                                 {"stale", !pool.fresh},
                                 {"ageSeconds", static_cast<qint64>((answer.at - pool.updatedAt) / 1000)},
                                 {"windows", windows}});
    }
    return {{"at", static_cast<qint64>(answer.at)},
            {"freshForSeconds", static_cast<qint64>(answer.freshFor / 1000)},
            {"recommended",
             answer.recommended.empty() ? QJsonValue(QJsonValue::Null) : QJsonValue(toQt(answer.recommended))},
            {"pools", pools}};
}

QJsonObject statusJson(const FleetReports::Answer &answer) {
    QJsonObject o = answer.report ? reportJson(*answer.report) : QJsonObject();
    QJsonArray machines;
    for (const auto &[name, lastPush] : answer.machines)
        machines.append(
            QJsonObject{{"name", toQt(name)},
                        {"lastPush", QDateTime::fromMSecsSinceEpoch(lastPush).toUTC().toString(Qt::ISODate)}});
    o.insert("machines", machines);
    return o;
}
