#include "infra/config/budgetfile.h"
#include "qtstd.h"

#include "infra/paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <utility>

BudgetFile::BudgetFile(QString path) : m_path(path.isEmpty() ? Paths::budgets() : std::move(path)) {}

Outcome BudgetFile::load(Budgets &budgets) const {
    QFile file(m_path);
    if (!file.exists()) {
        budgets.fromJson({});
        return {};
    }
    if (!file.open(QIODevice::ReadOnly))
        return Outcome::failure(toStd(QStringLiteral("Can't read %1").arg(m_path)));
    QJsonParseError parse;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError)
        return Outcome::failure(toStd(QStringLiteral("%1 isn't valid JSON: %2").arg(m_path, parse.errorString())));
    budgets.fromJson(doc.object());
    return {};
}

Outcome BudgetFile::save(const Budgets &budgets) {
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(QJsonDocument(budgets.toJson()).toJson(QJsonDocument::Indented)) < 0 || !file.commit())
        return Outcome::failure(toStd(QStringLiteral("Can't write %1").arg(m_path)));
    return {};
}
