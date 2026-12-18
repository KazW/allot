#include "infra/sqlite/budgetsettings.h"

#include "infra/config/budgetfile.h"
#include "infra/config/budgetjson.h"
#include "infra/paths.h"
#include "infra/sqlite/store.h"
#include "qtstd.h"

#include <QFile>
#include <QJsonDocument>
#include <utility>

namespace {
// The settings key the budgets document is kept under.
QString budgetsKey() { return QStringLiteral("budgets"); }
}  // namespace

BudgetSettings::BudgetSettings(QString importPath)
    : m_importPath(importPath.isEmpty() ? Paths::budgets() : std::move(importPath)) {}

Outcome BudgetSettings::load(Budgets &budgets) const {
    if (m_store == nullptr)
        return Outcome::failure("The database isn't open, so the budgets can't be read");
    if (const Outcome imported = importFile(); !imported.ok())
        return imported;
    std::optional<QString> stored;
    if (const Outcome read = m_store->readSetting(budgetsKey(), stored); !read.ok())
        return read;
    if (!stored) {
        readBudgetsJson(budgets, {});
        return {};
    }
    QJsonParseError parse;
    const QJsonDocument doc = QJsonDocument::fromJson(stored->toUtf8(), &parse);
    if (parse.error != QJsonParseError::NoError)
        return Outcome::failure(
            toStd(QStringLiteral("The stored budgets aren't valid JSON: %1").arg(parse.errorString())));
    readBudgetsJson(budgets, doc.object());
    return {};
}

Outcome BudgetSettings::save(const Budgets &budgets) {
    if (m_store == nullptr)
        return Outcome::failure("The database isn't open, so the budgets can't be saved");
    return store(budgets);
}

Outcome BudgetSettings::store(const Budgets &budgets) const {
    const QString json = QString::fromUtf8(QJsonDocument(budgetsJson(budgets)).toJson(QJsonDocument::Compact));
    if (!m_store->setSetting(budgetsKey(), json))
        return Outcome::failure("Can't store the budgets in the database");
    return {};
}

Outcome BudgetSettings::importFile() const {
    if (m_importPath.isEmpty() || !QFile::exists(m_importPath))
        return {};
    Budgets fromFile;
    if (const Outcome read = BudgetFile(m_importPath).load(fromFile); !read.ok())
        return read;
    if (const Outcome stored = store(fromFile); !stored.ok())
        return stored;
    // Moved aside, so it is taken in once; a later file replaces the copy.
    const QString aside = m_importPath + ".imported";
    QFile::remove(aside);
    if (!QFile::rename(m_importPath, aside))
        return Outcome::failure(
            toStd(QStringLiteral("Took in %1, but can't move it aside to %2").arg(m_importPath, aside)));
    return {};
}
