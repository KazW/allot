#include "infra/http/hubjson.h"

#include "qtstd.h"
#include "reportjson.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonValue>
#include <QStringList>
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
PushedMessage readMessage(const QJsonObject &o) {
    PushedMessage pushed;
    pushed.provider = text(o, "provider");
    pushed.account = text(o, "account");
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

template <typename T, typename Read> std::vector<T> readAll(const QJsonValue &value, Read read) {
    std::vector<T> items;
    const QJsonArray array = value.toArray();
    items.reserve(static_cast<std::size_t>(array.size()));
    std::transform(array.begin(), array.end(), std::back_inserter(items),
                   [&read](const QJsonValue &item) { return read(item.toObject()); });
    return items;
}

}  // namespace

bool readBatch(const QJsonObject &json, IngestBatch *batch, QString *error) {
    for (const char *list : {"messages", "readings"})
        if (json.contains(list) && !json.value(list).isArray()) {
            *error = QStringLiteral("\"%1\" must be an array").arg(QLatin1String(list));
            return false;
        }
    batch->machine = text(json, "machine");
    batch->messages = readAll<PushedMessage>(json.value("messages"), readMessage);
    batch->readings = readAll<Reading>(json.value("readings"), readReading);
    return true;
}

QJsonObject countJson(IngestCount count) {
    return {{"messages", count.messages}, {"readings", count.readings}, {"refused", count.refused}};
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

QString dispatchReason(const DispatchDecision &decision) {
    QStringList windows;
    windows.reserve(static_cast<qsizetype>(decision.windows.size()));
    std::transform(decision.windows.cbegin(), decision.windows.cend(), std::back_inserter(windows),
                   [](const std::string &window) { return toQt(window); });
    const QString in = windows.join(", ");
    QString reason;
    switch (decision.verdict) {
    case BudgetVerdict::Ok:
        reason = QStringLiteral("within budget");
        break;
    case BudgetVerdict::Near:
        reason = QStringLiteral("near budget or the plan's reserve in %1").arg(in);
        break;
    case BudgetVerdict::Over:
        reason = QStringLiteral("over budget in %1").arg(in);
        break;
    case BudgetVerdict::Reserve:
        reason = QStringLiteral("the plan's reserve is reached in %1").arg(in);
        break;
    }
    const QString priority = toQt(std::string(priorityName(decision.priority)));
    if (!decision.fresh)
        return reason + QStringLiteral("; readings are stale, so %1 priority may start (fail-open)").arg(priority);
    return reason
           + (decision.allow ? QStringLiteral("; %1 priority may start") : QStringLiteral("; %1 priority waits"))
                 .arg(priority);
}

QJsonObject budgetJson(const FleetReports::BudgetAnswer &answer) {
    const FleetReports::BudgetQuestion &question = answer.question;
    const DispatchDecision &decision = answer.decision;
    const bool known = decision.verdict != BudgetVerdict::Ok && decision.resetsAt > 0;
    return {{"provider", toQt(question.provider)},
            {"account", toQt(question.account)},
            {"project", toQt(question.project)},
            {"priority", toQt(std::string(priorityName(decision.priority)))},
            {"verdict", toQt(std::string(verdictName(decision.verdict)))},
            {"allow", decision.allow},
            {"fresh", decision.fresh},
            {"stale", !decision.fresh},
            {"resetsAt", known ? QJsonValue(static_cast<qint64>(decision.resetsAt)) : QJsonValue(QJsonValue::Null)},
            {"reason", dispatchReason(decision)}};
}
