#pragma once

#include "app/budgetservice.h"

#include <vector>

// The undo and redo stacks of budget edits. A step that fails (the budgets
// can't be read or written) leaves both stacks as they were, so a later redo
// can't apply a snapshot that was never taken.
class BudgetHistory {
  public:
    explicit BudgetHistory(BudgetService &budgets) : m_budgets(budgets) {}

    [[nodiscard]] bool canUndo() const { return !m_undo.empty(); }
    [[nodiscard]] bool canRedo() const { return !m_redo.empty(); }
    // Remembers the budgets as they were before an edit; a new edit ends the redo line.
    void record(const Budgets &before);
    BudgetEdit undo();
    BudgetEdit redo();

  private:
    BudgetEdit step(std::vector<Budgets> &from, std::vector<Budgets> &to);

    BudgetService &m_budgets;
    std::vector<Budgets> m_undo, m_redo;
};
