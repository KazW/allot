#include "domain/budgets.h"

#include "infra/paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>
#include <QSaveFile>

Budgets::Budgets(const QString &path) : m_path(path.isEmpty() ? Paths::budgets() : path) {}

bool Budgets::load(QString *error) {
    m_budgets.clear();
    QFile file(m_path);
    if (!file.exists())
        return true;
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("Can't read %1").arg(m_path);
        return false;
    }
    QJsonParseError parse;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError) {
        if (error)
            *error = QStringLiteral("%1 isn't valid JSON: %2").arg(m_path, parse.errorString());
        return false;
    }
    fromJson(doc.object());
    return true;
}

void Budgets::fromJson(const QJsonObject &o) {
    m_budgets.clear();
    m_names.clear();
    m_merges.clear();
    m_order.clear();
    const QJsonObject names = o.value("names").toObject();
    for (auto it = names.begin(); it != names.end(); ++it)
        if (!it.value().toString().trimmed().isEmpty())
            m_names.insert(it.key(), it.value().toString().trimmed());
    // A hand-edited file could hold a loop; drop the link that closes it so
    // resolve() always ends.
    const QJsonObject merges = o.value("merges").toObject();
    for (auto it = merges.begin(); it != merges.end(); ++it) {
        const QString into = it.value().toString();
        if (!into.isEmpty() && it.key() != into && resolve(into) != it.key())
            m_merges.insert(it.key(), into);
    }
    // Files from before the order was kept list merges alphabetically.
    for (const auto &v : o.value("mergeOrder").toArray())
        if (m_merges.contains(v.toString()) && !m_order.contains(v.toString()))
            m_order.append(v.toString());
    QStringList rest = m_merges.keys();
    rest.sort();
    for (const QString &from : std::as_const(rest))
        if (!m_order.contains(from))
            m_order.append(from);
    const QJsonObject projects = o.value("projects").toObject();
    for (auto it = projects.begin(); it != projects.end(); ++it) {
        const QJsonObject b = it.value().toObject();
        const Budget budget{b.value("weekly").toDouble(-1), b.value("session").toDouble(-1),
                            b.value("fable").toDouble(-1)};
        if (budget.isSet())
            m_budgets.insert(it.key(), budget);
    }
}

QJsonObject Budgets::toJson() const {
    QJsonObject projects;
    for (auto it = m_budgets.begin(); it != m_budgets.end(); ++it) {
        QJsonObject b;
        if (it->weekly >= 0)
            b.insert("weekly", it->weekly);
        if (it->session >= 0)
            b.insert("session", it->session);
        if (it->fable >= 0)
            b.insert("fable", it->fable);
        projects.insert(it.key(), b);
    }
    QJsonObject names;
    QJsonObject merges;
    for (auto it = m_names.begin(); it != m_names.end(); ++it)
        names.insert(it.key(), it.value());
    for (auto it = m_merges.begin(); it != m_merges.end(); ++it)
        merges.insert(it.key(), it.value());
    QJsonObject o{{"projects", projects}};
    if (!names.isEmpty())
        o.insert("names", names);
    if (!merges.isEmpty()) {
        o.insert("merges", merges);
        o.insert("mergeOrder", QJsonArray::fromStringList(m_order));
    }
    return o;
}

bool Budgets::save(QString *error) const {
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(toJson()).toJson(QJsonDocument::Indented)) < 0
        || !file.commit()) {
        if (error)
            *error = QStringLiteral("Can't write %1").arg(m_path);
        return false;
    }
    return true;
}

void Budgets::set(const QString &project, const Budget &budget) {
    if (budget.isSet())
        m_budgets.insert(project, budget);
    else
        m_budgets.remove(project);
}

void Budgets::clear(const QString &project) { m_budgets.remove(project); }

void Budgets::setName(const QString &project, const QString &name) {
    if (name.trimmed().isEmpty())
        m_names.remove(project);
    else
        m_names.insert(project, name.trimmed());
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
    while (!level.isEmpty()) {
        QStringList next;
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
    for (const QString &member : mergedInto(root))
        if (m_budgets.value(member).isSet())
            return member;
    return {};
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
