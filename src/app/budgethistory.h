#pragma once

#include "app/budgetservice.h"

#include <QJsonObject>
#include <QList>

// The undo and redo stacks of budget edits. A step that fails (the budgets
// can't be read or written) leaves both stacks as they were, so a later redo
// can't apply a snapshot that was never taken.
class BudgetHistory {
  public:
    explicit BudgetHistory(BudgetService &budgets) : m_budgets(budgets) {}

    [[nodiscard]] bool canUndo() const { return !m_undo.isEmpty(); }
    [[nodiscard]] bool canRedo() const { return !m_redo.isEmpty(); }
    // Remembers the budgets as they were before an edit; a new edit ends the redo line.
    void record(const QJsonObject &before);
    BudgetEdit undo();
    BudgetEdit redo();

  private:
    BudgetEdit step(QList<QJsonObject> &from, QList<QJsonObject> &to);

    BudgetService &m_budgets;
    QList<QJsonObject> m_undo, m_redo;
};
