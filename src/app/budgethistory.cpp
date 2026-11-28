#include "app/budgethistory.h"

void BudgetHistory::record(const QJsonObject &before) {
    m_undo.append(before);
    m_redo.clear();
}

BudgetEdit BudgetHistory::undo() { return step(m_undo, m_redo); }

BudgetEdit BudgetHistory::redo() { return step(m_redo, m_undo); }

BudgetEdit BudgetHistory::step(QList<QJsonObject> &from, QList<QJsonObject> &to) {
    if (from.isEmpty())
        return {};
    // Look at the target without taking it: only a step that worked moves it.
    BudgetEdit edit = m_budgets.restore(from.last());
    if (!edit.ok())
        return edit;
    from.removeLast();
    to.append(edit.before);
    return edit;
}
