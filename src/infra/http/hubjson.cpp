#include "infra/http/hubjson.h"

#include "qtstd.h"
#include "reportjson.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonValue>
#include <QStringList>
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>
#include <utility>

namespace {
std::string text(const QJsonObject &o, const char *key) { return toStd(o.value(key).toString()); }
// A 64-bit integer, a JSON number or (as ProtoJSON writes it) a decimal string; -1 when it is neither.
std::int64_t integer(const QJsonValue &v) {
    if (!v.isString())
        return v.toInteger(-1);
    bool whole = false;
    const qint64 number = v.toString().toLongLong(&whole);
    return whole ? number : -1;
}
std::int64_t integer(const QJsonObject &o, const char *key) { return integer(o.value(key)); }
// A time that may be left out, 0 then, under its lowerCamelCase key or else its Proto field name.
std::int64_t optionalTime(const QJsonObject &o, const char *key, const char *protoName) {
    const QJsonValue v = o.value(key);
    return std::max<std::int64_t>(0, integer(v.isUndefined() || v.isNull() ? o.value(protoName) : v));
}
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
    r.resetsAt = optionalTime(o, "resetsAt", "resets_at");
    r.session = text(o, "session");
    r.account = text(o, "account");
    return r;
}

LimitEvent readLimit(const QJsonObject &o) {
    LimitEvent l;
    l.provider = text(o, "provider");
    l.account = text(o, "account");
    l.ts = integer(o, "ts");
    l.retryAt = optionalTime(o, "retryAt", "retry_at");
    l.resetsAt = optionalTime(o, "resetsAt", "resets_at");
    l.session = text(o, "session");
    l.model = text(o, "model");
    l.code = text(o, "code");
    return l;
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
    for (const char *list : {"messages", "readings", "limits"})
        if (json.contains(list) && !json.value(list).isArray()) {
            *error = QStringLiteral("\"%1\" must be an array").arg(QLatin1String(list));
            return false;
        }
    batch->machine = text(json, "machine");
    batch->messages = readAll<PushedMessage>(json.value("messages"), readMessage);
    batch->readings = readAll<Reading>(json.value("readings"), readReading);
    batch->limits = readAll<LimitEvent>(json.value("limits"), readLimit);
    return true;
}

QJsonObject countJson(const IngestCount &count) {
    return {{"messages", count.messages},
            {"readings", count.readings},
            {"limits", count.limits},
            {"duplicates", count.duplicates},
            {"refused", count.refused}};
}

namespace {
QJsonValue orNull(std::optional<std::int64_t> value) {
    return value ? QJsonValue(static_cast<qint64>(*value)) : QJsonValue(QJsonValue::Null);
}

QJsonValue orNull(std::optional<double> value) { return value ? QJsonValue(*value) : QJsonValue(QJsonValue::Null); }
}  // namespace

QJsonObject poolWindowJson(const PoolWindow &w) {
    return {{"window", toQt(w.window)},
            {"percent", w.percentKnown() ? QJsonValue(w.percent) : QJsonValue(QJsonValue::Null)},
            {"resetsAt", w.resetsAt > 0 ? QJsonValue(static_cast<qint64>(w.resetsAt)) : QJsonValue(QJsonValue::Null)},
            {"at", static_cast<qint64>(w.at)},
            {"label", toQt(w.label)},
            {"shortLabel", toQt(w.shortLabel)},
            {"primary", w.primary},
            {"remaining", w.percentKnown() ? QJsonValue(w.remaining) : QJsonValue(QJsonValue::Null)},
            {"lengthSeconds", orNull(w.lengthSeconds)},
            {"active", w.active},
            {"startedAt", orNull(w.startedAt)},
            {"pacePercent", orNull(w.pacePercent)},
            {"paceDelta", orNull(w.paceDelta)},
            {"paceStatus", toQt(paceStatusName(w.paceStatus))},
            {"tokens", orNull(w.tokens)},
            {"estimated", w.estimated}};
}

namespace {
QJsonValue timeOrNull(std::int64_t ms) {
    return ms > 0 ? QJsonValue(static_cast<qint64>(ms)) : QJsonValue(QJsonValue::Null);
}

QJsonObject poolJson(const Pool &pool, std::int64_t now) {
    QJsonArray windows;
    for (const PoolWindow &w : pool.windows)
        windows.append(poolWindowJson(w));
    return {{"id", toQt(pool.id)},
            {"provider", toQt(pool.provider)},
            {"account", toQt(pool.account)},
            {"headroom", pool.headroomKnown() ? QJsonValue(pool.headroom) : QJsonValue(QJsonValue::Null)},
            {"tightest", toQt(pool.tightest)},
            {"updatedAt", static_cast<qint64>(pool.updatedAt)},
            {"fresh", pool.fresh},
            {"stale", !pool.fresh},
            {"ageSeconds", static_cast<qint64>((now - pool.updatedAt) / 1000)},
            {"limited", pool.limited},
            {"limitedAt", timeOrNull(pool.limitedAt)},
            {"retryAt", timeOrNull(pool.retryAt)},
            {"windows", windows}};
}
}  // namespace

QJsonObject poolsJson(const HubService::PoolsAnswer &answer) {
    QJsonArray pools;
    for (const Pool &pool : answer.pools)
        pools.append(poolJson(pool, answer.at));
    return {{"at", static_cast<qint64>(answer.at)},
            {"freshForSeconds", static_cast<qint64>(answer.freshFor / 1000)},
            {"recommended",
             answer.recommended.empty() ? QJsonValue(QJsonValue::Null) : QJsonValue(toQt(answer.recommended))},
            {"pools", pools}};
}

namespace {
// The windows of the report under one key each, "windowReports" and each
// project's "windowUsage": a schema can describe a map, not keys named by the data.
void insertWindowMaps(QJsonObject *json, const Report &report) {
    QJsonObject windowReports;
    for (const WindowState &w : report.windows)
        windowReports.insert(toQt(w.spec.id), json->value(toQt(w.spec.id)));
    QJsonArray projects;
    for (const ProjectUsage &p : report.projects) {
        QJsonObject project = projectJson(report, p);
        QJsonObject windowUsage;
        for (const auto &[id, usage] : p.windows)
            windowUsage.insert(toQt(id), project.value(toQt(id)));
        project.insert("windowUsage", windowUsage);
        projects.append(project);
    }
    json->insert("windowReports", windowReports);
    json->insert("projects", projects);
}
}  // namespace

QJsonObject statusJson(const FleetReports::Answer &answer) {
    QJsonObject o;
    if (answer.report) {
        o = reportJson(*answer.report);
        insertWindowMaps(&o, *answer.report);
    }
    QJsonArray machines;
    for (const auto &[name, lastPush] : answer.machines)
        machines.append(
            QJsonObject{{"name", toQt(name)},
                        {"lastPush", QDateTime::fromMSecsSinceEpoch(lastPush).toUTC().toString(Qt::ISODate)}});
    o.insert("machines", machines);
    if (answer.pool && answer.report)
        o.insert("pool", poolJson(*answer.pool, answer.report->now));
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
    if (decision.limited)
        return (*decision.limited ? QStringLiteral("the account hit its limit; %1 priority waits")
                                  : QStringLiteral("the plan reports only its limits, and none is hit; %1 priority "
                                                   "may start"))
            .arg(priority);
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

namespace {
// A string that may be left out (or null): false when it is there and isn't one.
bool optionalString(const QJsonObject &o, const char *key, QString *value) {
    const QJsonValue v = o.value(key);
    if (v.isUndefined() || v.isNull())
        return true;
    *value = v.toString();
    return v.isString();
}

bool readCandidate(const QJsonValue &value, SelectCandidate *candidate, QString *error) {
    const QJsonObject o = value.toObject();
    const QString id = o.value("id").toString();
    if (!value.isObject() || id.isEmpty()) {
        *error = QStringLiteral("Each candidate is an object with an \"id\"");
        return false;
    }
    // Hive's resolved candidates carry the account under "allot"; a dispatcher's own may not.
    const QJsonObject where = o.value("allot").isObject() ? o.value("allot").toObject() : o;
    QString provider;
    QString account;
    QString group;
    if (!optionalString(where, "provider", &provider) || !optionalString(where, "account", &account)
        || !optionalString(where, "group", &group) || provider.isEmpty() || account.isEmpty()) {
        *error = QStringLiteral("The candidate %1 names its provider and account (strings)").arg(id);
        return false;
    }
    QString tier = QStringLiteral("subscription");
    const std::optional<CandidateTier> known = optionalString(o, "tier", &tier) ? tierNamed(toStd(tier)) : std::nullopt;
    if (!known) {
        *error = QStringLiteral("The candidate %1's tier is one of subscription, overflow, api").arg(id);
        return false;
    }
    *candidate = {toStd(id), toStd(provider), toStd(account), toStd(group), *known};
    return true;
}

// The request's fields other than its candidates.
bool readSelectOptions(const QJsonObject &json, FleetReports::SelectQuestion *question, QString *error) {
    QString project;
    QString priority = QStringLiteral("normal");
    QString strategy = QStringLiteral("drain_soonest_reset");
    if (!optionalString(json, "project", &project)) {
        *error = QStringLiteral("project is a string");
        return false;
    }
    const std::optional<Priority> wanted =
        optionalString(json, "priority", &priority) ? priorityNamed(toStd(priority)) : std::nullopt;
    const std::optional<SelectStrategy> how =
        optionalString(json, "strategy", &strategy) ? strategyNamed(toStd(strategy)) : std::nullopt;
    const QJsonValue avoid = json.value("avoid_cold_start");
    const bool avoidGiven = !avoid.isUndefined() && !avoid.isNull();
    if (!wanted || !how || (avoidGiven && !avoid.isBool())) {
        *error = QStringLiteral("priority is one of low, normal, high, critical; strategy one of "
                                "drain_soonest_reset, sequential, balance; avoid_cold_start true or false");
        return false;
    }
    question->project = toStd(project);
    question->priority = *wanted;
    question->options.strategy = *how;
    question->options.avoidColdStart = avoidGiven ? avoid.toBool() : *how == SelectStrategy::DrainSoonestReset;
    return true;
}

QString percent(double value) { return QString::number(value, 'g', 4); }

QJsonObject candidateJson(const SelectCandidate &c) {
    return {{"id", toQt(c.id)},
            {"provider", toQt(c.provider)},
            {"account", toQt(c.account)},
            {"group", toQt(c.group)},
            {"tier", toQt(std::string(tierName(c.tier)))}};
}

// Why a candidate stands where it does, in a few words.
QString candidateReason(const CandidateState &s) {
    if (s.candidate.tier == CandidateTier::Overflow)
        return QStringLiteral("overflow: unmetered, for when no subscription may start");
    if (!s.known)
        return QStringLiteral("the hub has no report of this account; it may start (fail-open)");
    QString reason = dispatchReason(s.decision);
    if (s.spillover)
        reason += QStringLiteral("; a short window is nearly spent");
    if (s.coldStart)
        reason += QStringLiteral("; its %1 window hasn't started").arg(toQt(s.longest));
    return reason;
}

QJsonObject rankedJson(const CandidateState &s) {
    QJsonObject o = candidateJson(s.candidate);
    QJsonArray windows;
    for (const SelectWindow &w : s.windows)
        windows.append(QJsonObject{{"window", toQt(w.window)},
                                   {"percent", w.percent},
                                   {"resetsAt", timeOrNull(w.resetsAt)},
                                   {"active", w.active}});
    o.insert("allow", s.decision.allow);
    o.insert("verdict", toQt(std::string(verdictName(s.decision.verdict))));
    o.insert("fresh", s.fresh());
    o.insert("stale", !s.fresh());
    o.insert("headroom", s.headroom ? QJsonValue(*s.headroom) : QJsonValue(QJsonValue::Null));
    o.insert("resetsAt", timeOrNull(s.resetsAt));
    o.insert("windows", windows);
    o.insert("reason", candidateReason(s));
    return o;
}

// Why the strategy chose a fresh subscription.
QString strategyReason(const CandidateState &s, SelectStrategy strategy) {
    QString why;
    switch (strategy) {
    case SelectStrategy::DrainSoonestReset:
        why = s.resetsAt > 0 ? QStringLiteral("%1 resets soonest").arg(toQt(s.longest))
                             : QStringLiteral("none that may start has a reset known");
        break;
    case SelectStrategy::Sequential:
        why = QStringLiteral("the first in order that may start");
        break;
    case SelectStrategy::Balance:
        why = QStringLiteral("the most headroom");
        break;
    }
    if (s.headroom)
        why += QStringLiteral(" (%1% left)").arg(percent(*s.headroom));
    if (s.coldStart)
        why += QStringLiteral("; its %1 window starts with this work").arg(toQt(s.longest));
    if (s.spillover)
        why += QStringLiteral("; every fresh candidate's short window is nearly spent");
    return toQt(std::string(strategyName(strategy))) + QStringLiteral(": ") + why;
}

QString selectionReason(const FleetReports::SelectQuestion &question, const FleetReports::SelectAnswer &answer) {
    const CandidateState &first = answer.ranked.front();
    if (!answer.selection.allow)
        return QStringLiteral("no candidate may start; the first to: %1: %2")
            .arg(toQt(first.candidate.id), candidateReason(first));
    if (first.candidate.tier == CandidateTier::Overflow)
        return QStringLiteral("no subscription may start; overflow takes the work");
    if (!first.known || !first.fresh())
        return QStringLiteral("no candidate with fresh readings may start; %1").arg(candidateReason(first));
    return strategyReason(first, question.options.strategy);
}
}  // namespace

bool readSelect(const QJsonObject &json, FleetReports::SelectQuestion *question, QString *error) {
    if (!readSelectOptions(json, question, error))
        return false;
    const QJsonArray candidates = json.value("candidates").toArray();
    if (candidates.isEmpty()) {
        *error = QStringLiteral("\"candidates\" is an array of at least one");
        return false;
    }
    question->candidates.clear();
    question->candidates.reserve(static_cast<std::size_t>(candidates.size()));
    for (const auto &value : candidates) {
        SelectCandidate candidate;
        if (!readCandidate(value, &candidate, error))
            return false;
        question->candidates.push_back(std::move(candidate));
    }
    return true;
}

QJsonObject selectJson(const FleetReports::SelectQuestion &question, const FleetReports::SelectAnswer &answer) {
    const Selection &selection = answer.selection;
    QJsonArray ranked;
    for (const CandidateState &s : answer.ranked)
        ranked.append(rankedJson(s));
    const QJsonValue selected =
        selection.allow ? QJsonValue(candidateJson(answer.ranked.front().candidate)) : QJsonValue(QJsonValue::Null);
    return {{"allow", selection.allow},
            {"selected", selected},
            {"verdict", toQt(std::string(verdictName(selection.verdict)))},
            {"fresh", selection.fresh},
            {"stale", !selection.fresh},
            {"resetsAt", timeOrNull(selection.resetsAt)},
            {"reason", selectionReason(question, answer)},
            {"ranked", ranked}};
}
