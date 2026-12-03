#include "domain/budgets.h"

#include <QJsonArray>
#include <algorithm>
#include <utility>

namespace {

// The shares in `object` that are numbers `valid` accepts.
Budget readShares(const QJsonObject &object, bool (*valid)(double)) {
    Budget budget;
    for (auto share = object.begin(); share != object.end(); ++share)
        if (share.value().isDouble() && valid(share.value().toDouble()))
            budget.setShare(share.key(), share.value().toDouble());
    return budget;
}

QStringList readReserveUsers(const QJsonArray &array) {
    QStringList users;
    for (const auto &v : array)
        if (!v.toString().isEmpty() && !users.contains(v.toString()))
            users.append(v.toString());
    return users;
}

QHash<QString, QString> readNames(const QJsonObject &names) {
    QHash<QString, QString> out;
    for (auto it = names.begin(); it != names.end(); ++it)
        if (!it.value().toString().trimmed().isEmpty())
            out.insert(it.key(), it.value().toString().trimmed());
    return out;
}

QHash<QString, Budget> readProjects(const QJsonObject &projects) {
    QHash<QString, Budget> out;
    for (auto it = projects.begin(); it != projects.end(); ++it) {
        const Budget budget = readShares(it.value().toObject(), [](double v) { return v >= 0; });
        if (budget.isSet())
            out.insert(it.key(), budget);
    }
    return out;
}

QJsonObject sharesJson(const Budget &budget) {
    QJsonObject b;
    for (auto share = budget.shares.begin(); share != budget.shares.end(); ++share)
        b.insert(share.key(), share.value());
    return b;
}

QJsonObject stringMapJson(const QHash<QString, QString> &map) {
    QJsonObject o;
    for (auto it = map.begin(); it != map.end(); ++it)
        o.insert(it.key(), it.value());
    return o;
}

}  // namespace

void Budgets::fromJson(const QJsonObject &o) {
    m_budgets.clear();
    m_names.clear();
    m_merges.clear();
    m_order.clear();
    m_default = readShares(o.value("default").toObject(), [](double v) { return v > 0 && v <= 100; });
    m_reserve = readShares(o.value("reserve").toObject(), Budget::validReserve);
    m_reserveUsers = readReserveUsers(o.value("reserveUsers").toArray());
    m_names = readNames(o.value("names").toObject());
    // A hand-edited file could hold a loop; drop the link that closes it so
    // resolve() always ends.
    const QJsonObject mergeObject = o.value("merges").toObject();
    for (auto it = mergeObject.begin(); it != mergeObject.end(); ++it) {
        const QString into = it.value().toString();
        if (!into.isEmpty() && it.key() != into && resolve(into) != it.key())
            m_merges.insert(it.key(), into);
    }
    // Files from before the order was kept list mergeObject alphabetically.
    const auto vList = o.value("mergeOrder").toArray();
    for (const auto &v : vList)
        if (m_merges.contains(v.toString()) && !m_order.contains(v.toString()))
            m_order.append(v.toString());
    QStringList rest = m_merges.keys();
    rest.sort();
    for (const QString &from : std::as_const(rest))
        if (!m_order.contains(from))
            m_order.append(from);
    m_budgets = readProjects(o.value("projects").toObject());
}

QJsonObject Budgets::toJson() const {
    QJsonObject projects;
    for (auto it = m_budgets.begin(); it != m_budgets.end(); ++it)
        projects.insert(it.key(), sharesJson(it.value()));
    const QJsonObject nameObject = stringMapJson(m_names);
    const QJsonObject mergeObject = stringMapJson(m_merges);
    QJsonObject o{{"projects", projects}};
    if (m_default.isSet())
        o.insert("default", sharesJson(m_default));
    if (m_reserve.isSet())
        o.insert("reserve", sharesJson(m_reserve));
    if (!m_reserveUsers.isEmpty()) {
        QStringList users = m_reserveUsers;
        users.sort();
        o.insert("reserveUsers", QJsonArray::fromStringList(users));
    }
    if (!nameObject.isEmpty())
        o.insert("names", nameObject);
    if (!mergeObject.isEmpty()) {
        o.insert("merges", mergeObject);
        o.insert("mergeOrder", QJsonArray::fromStringList(m_order));
    }
    return o;
}

void Budgets::set(const QString &project, const Budget &budget) {
    if (budget.isSet())
        m_budgets.insert(project, budget);
    else
        m_budgets.remove(project);
}

void Budgets::clear(const QString &project) { m_budgets.remove(project); }

void Budgets::setName(const QString &project, const QString &display) {
    if (display.trimmed().isEmpty())
        m_names.remove(project);
    else
        m_names.insert(project, display.trimmed());
}

QString Budgets::resolve(const QString &project) const {
    QString at = project;
    // Bounded by the number of links, as a guard against a loop slipping in.
    for (int i = 0; i <= m_merges.size() && m_merges.contains(at); ++i)
        at = m_merges.value(at);
    return at;
}

QStringList Budgets::mergedInto(const QString &target) const {
    QStringList found;
    QStringList level{target};
    QStringList next;
    // loop bound: each level holds only projects not yet in `found`, so there are at most one more level than merge
    // entries (the first level is the target alone).
    while (!level.isEmpty()) {
        next.clear();
        for (const QString &parent : level)
            for (auto it = m_merges.begin(); it != m_merges.end(); ++it)
                if (it.value() == parent && !found.contains(it.key()) && !next.contains(it.key()))
                    next.append(it.key());
        found += next;
        level = next;
    }
    // A project joined the target when the last link of its chain was made.
    QHash<QString, QPair<int, int>> rank;
    for (const QString &member : std::as_const(found)) {
        int joined = -1;
        for (QString at = member; at != target; at = m_merges.value(at))
            joined = std::max(joined, static_cast<int>(m_order.indexOf(at)));
        rank.insert(member, {joined, static_cast<int>(m_order.indexOf(member))});
    }
    std::sort(found.begin(), found.end(),
              [&](const QString &x, const QString &y) { return rank.value(x) < rank.value(y); });
    return found;
}

QString Budgets::governing(const QString &project) const {
    QString root = resolve(project);
    if (m_budgets.value(root).isSet())
        return root;
    const auto memberList = mergedInto(root);
    const auto withBudget = std::find_if(memberList.cbegin(), memberList.cend(),
                                         [this](const QString &member) { return m_budgets.value(member).isSet(); });
    return withBudget != memberList.cend() ? *withBudget : QString();
}

Budget Budgets::effective(const QString &project) const {
    const QString from = governing(project);
    return from.isEmpty() ? Budget{} : m_budgets.value(from);
}

bool Budgets::merge(const QString &from, const QString &into, QString *error) {
    const auto refuse = [&](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    if (from == into)
        return refuse(QStringLiteral("%1 can't be merged into itself").arg(from));
    // Walk INTO's chain: reaching FROM anywhere along it would close a loop.
    bool loops = false;
    for (QString at = into; m_merges.contains(at) && !loops; at = m_merges.value(at))
        loops = m_merges.value(at) == from;
    if (loops)
        return refuse(QStringLiteral("%1 is already merged into %2 (directly or through other merges), so merging "
                                     "it the other way would make a loop")
                          .arg(into, from));
    m_merges.insert(from, into);
    m_order.removeAll(from);
    m_order.append(from);
    return true;
}

Budgets::Applied Budgets::applied(const QString &project) const {
    const Budget own = effective(project);
    if (own.isSet())
        return {own, false};
    return {m_default, m_default.isSet()};
}

bool Budgets::isReserveUser(const QString &project) const {
    const QString root = resolve(project);
    if (m_reserveUsers.contains(root))
        return true;
    const QStringList members = mergedInto(root);
    return std::any_of(members.begin(), members.end(), [&](const QString &m) { return m_reserveUsers.contains(m); });
}

void Budgets::setReserveUser(const QString &project, bool allowed) {
    if (allowed) {
        if (!m_reserveUsers.contains(project))
            m_reserveUsers.append(project);
        return;
    }
    // Not a reserve user means none of the merged group is: the marks that
    // would still make it one are dropped with it.
    const QString root = resolve(project);
    m_reserveUsers.removeAll(root);
    const auto memberList = mergedInto(root);
    for (const QString &member : memberList)
        m_reserveUsers.removeAll(member);
}
