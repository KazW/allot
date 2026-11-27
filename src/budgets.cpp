#include "budgets.h"

#include "paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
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
    const QJsonObject projects = o.value("projects").toObject();
    for (auto it = projects.begin(); it != projects.end(); ++it) {
        const QJsonObject b = it.value().toObject();
        Budget budget{b.value("weekly").toDouble(-1), b.value("session").toDouble(-1), b.value("fable").toDouble(-1)};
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
    return {{"projects", projects}};
}

bool Budgets::save(QString *error) const {
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(QJsonDocument(toJson()).toJson(QJsonDocument::Indented)) < 0 || !file.commit()) {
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
