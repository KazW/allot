#pragma once

#include "domain/budgets.h"
#include "domain/outcome.h"

// Where the budgets, names and merges are kept between runs.
class BudgetStore {
  public:
    BudgetStore() = default;
    BudgetStore(const BudgetStore &) = delete;
    BudgetStore &operator=(const BudgetStore &) = delete;
    BudgetStore(BudgetStore &&) = delete;
    BudgetStore &operator=(BudgetStore &&) = delete;
    virtual ~BudgetStore() = default;
    // Replaces what budgets holds with what is stored; nothing stored is an
    // empty set, not an error.
    virtual Outcome load(Budgets &budgets) const = 0;
    // Stores the budgets whole, so a crash never leaves half of them.
    virtual Outcome save(const Budgets &budgets) = 0;
};
