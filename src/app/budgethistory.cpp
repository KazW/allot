#include "app/budgethistory.h"

#include "domain/contract.h"

#include <cstddef>

void BudgetHistory::record(const Budgets &before) {
    m_undo.push_back(before);
    m_redo.clear();
}

BudgetEdit BudgetHistory::undo() { return step(m_undo, m_redo); }

BudgetEdit BudgetHistory::redo() { return step(m_redo, m_undo); }

BudgetEdit BudgetHistory::step(std::vector<Budgets> &from, std::vector<Budgets> &to) {
    // A step moves a snapshot from one of the two stacks to the other.
    ALLOT_EXPECT((&from == &m_undo && &to == &m_redo) || (&from == &m_redo && &to == &m_undo));
    if (from.empty())
        return {};
    const std::size_t held = from.size() + to.size();
    // Look at the target without taking it: only a step that worked moves it.
    BudgetEdit edit = m_budgets.restore(from.back());
    if (!edit.ok()) {
        ALLOT_EXPECT(from.size() + to.size() == held);
        return edit;
    }
    from.pop_back();
    to.push_back(edit.before);
    // Nothing is made or lost: the snapshot only changed sides.
    ALLOT_EXPECT(from.size() + to.size() == held);
    return edit;
}
