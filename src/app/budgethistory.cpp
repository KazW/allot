#include "app/budgethistory.h"

void BudgetHistory::record(const Budgets &before) {
    m_undo.push_back(before);
    m_redo.clear();
}

BudgetEdit BudgetHistory::undo() { return step(m_undo, m_redo); }

BudgetEdit BudgetHistory::redo() { return step(m_redo, m_undo); }

BudgetEdit BudgetHistory::step(std::vector<Budgets> &from, std::vector<Budgets> &to) {
    if (from.empty())
        return {};
    // Look at the target without taking it: only a step that worked moves it.
    BudgetEdit edit = m_budgets.restore(from.back());
    if (!edit.ok())
        return edit;
    from.pop_back();
    to.push_back(edit.before);
    return edit;
}
