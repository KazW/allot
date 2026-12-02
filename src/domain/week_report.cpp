#include "domain/week_report.h"
#include "qtjson.h"

#include <QDateTime>
#include <QJsonArray>
#include <cmath>
#include <cstdint>

namespace {
QJsonValue maybe(double value) { return value < 0 ? QJsonValue() : QJsonValue(std::round(value * 100) / 100); }
QString iso(std::int64_t ms) { return QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODate); }

QJsonObject tokensJson(const Tokens &t) {
    return {{"input", static_cast<long long>(t.input)},
            {"output", static_cast<long long>(t.output)},
            {"cacheWrite5m", static_cast<long long>(t.cacheWrite5m)},
            {"cacheWrite1h", static_cast<long long>(t.cacheWrite1h)},
            {"cacheRead", static_cast<long long>(t.cacheRead)},
            {"total", static_cast<long long>(t.total())}};
}
}

QJsonObject WeekReport::toJson() const {
    QJsonArray list;
    for (const WeekProject &p : projects) {
        QJsonObject models;
        for (auto it = p.byModel.begin(); it != p.byModel.end(); ++it)
            models.insert(it.key(), tokensJson(it.value()));
        list.append(QJsonObject{{"path", p.path},
                                {"name", p.name},
                                {"merged", QJsonArray::fromStringList(p.merged)},
                                {"percent", maybe(p.percent)},
                                {"tokenShare", maybe(p.tokenShare)},
                                {"tokens", tokensJson(p.tokens)},
                                {"byModel", models}});
    }
    QJsonObject o{{"account", accountJson(account)},
                  {"window", toQt(window.id)},
                  {"label", toQt(window.label)},
                  {"offset", offset},
                  {"start", iso(start)},
                  {"end", iso(end)},
                  {"hasEarlier", hasEarlier},
                  {"known", known},
                  {"calibrated", calibrated},
                  {"percent", maybe(percent)},
                  {"local", maybe(local)},
                  {"elsewhere", maybe(elsewhere)},
                  {"tokens", tokensJson(tokens)},
                  {"projects", list}};
    // Said in words too, for a reader that doesn't look at "known".
    o.insert("note", known ? QJsonValue("Usage only: budgets have no history.")
                           : QJsonValue("The plan's percentage isn't known for this week (no readings of it), so "
                                        "projects show their share of the week's tokens. Budgets have no history."));
    return o;
}
