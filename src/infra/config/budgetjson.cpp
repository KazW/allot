#include "infra/config/budgetjson.h"

#include "qtstd.h"

#include <QJsonArray>
#include <QJsonValue>
#include <algorithm>
#include <iterator>
#include <string>

namespace {
Budget readShares(const QJsonObject &object) {
    Budget budget;
    for (auto share = object.begin(); share != object.end(); ++share)
        if (share.value().isDouble())
            budget.shares.insert_or_assign(toStd(share.key()), share.value().toDouble());
    return budget;
}

std::map<std::string, std::string> readStrings(const QJsonObject &object) {
    std::map<std::string, std::string> out;
    for (auto it = object.begin(); it != object.end(); ++it)
        out.insert_or_assign(toStd(it.key()), toStd(it.value().toString()));
    return out;
}

// Names are user text: trimmed with Unicode rules (no-break and ideographic
// spaces too) before the core, which trims ASCII, sees them.
std::map<std::string, std::string> readNames(const QJsonObject &object) {
    std::map<std::string, std::string> out;
    for (auto it = object.begin(); it != object.end(); ++it)
        out.insert_or_assign(toStd(it.key()), toStd(it.value().toString().trimmed()));
    return out;
}

std::vector<std::string> readList(const QJsonArray &array) {
    std::vector<std::string> out;
    out.reserve(static_cast<std::size_t>(array.size()));
    std::transform(array.begin(), array.end(), std::back_inserter(out),
                   [](const QJsonValue &v) { return toStd(v.toString()); });
    return out;
}

QJsonObject stringsObject(const std::map<std::string, std::string> &map) {
    QJsonObject o;
    for (const auto &[key, value] : map)
        o.insert(toQt(key), toQt(value));
    return o;
}

QJsonArray listArray(const std::vector<std::string> &list) {
    QJsonArray a;
    for (const std::string &item : list)
        a.append(toQt(item));
    return a;
}
}  // namespace

QJsonObject sharesObject(const Budget &budget) {
    QJsonObject b;
    for (const auto &[window, percent] : budget.shares)
        b.insert(toQt(window), percent);
    return b;
}

void readBudgetsJson(Budgets &budgets, const QJsonObject &json) {
    BudgetsData data;
    const QJsonObject projects = json.value("projects").toObject();
    for (auto it = projects.begin(); it != projects.end(); ++it)
        data.projects.insert_or_assign(toStd(it.key()), readShares(it.value().toObject()));
    data.defaultBudget = readShares(json.value("default").toObject());
    data.reserve = readShares(json.value("reserve").toObject());
    data.reserveUsers = readList(json.value("reserveUsers").toArray());
    data.names = readNames(json.value("names").toObject());
    data.merges = readStrings(json.value("merges").toObject());
    data.mergeOrder = readList(json.value("mergeOrder").toArray());
    budgets.load(data);
}

QJsonObject budgetsJson(const Budgets &budgets) {
    const BudgetsData data = budgets.data();
    QJsonObject projects;
    for (const auto &[project, budget] : data.projects)
        projects.insert(toQt(project), sharesObject(budget));
    QJsonObject o{{"projects", projects}};
    if (data.defaultBudget.isSet())
        o.insert("default", sharesObject(data.defaultBudget));
    if (data.reserve.isSet())
        o.insert("reserve", sharesObject(data.reserve));
    if (!data.reserveUsers.empty())
        o.insert("reserveUsers", listArray(data.reserveUsers));
    if (!data.names.empty())
        o.insert("names", stringsObject(data.names));
    if (!data.merges.empty()) {
        o.insert("merges", stringsObject(data.merges));
        o.insert("mergeOrder", listArray(data.mergeOrder));
    }
    return o;
}
