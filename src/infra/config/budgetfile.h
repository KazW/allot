#pragma once

#include "domain/budget_store.h"

#include <QString>

// The budgets file (~/.config/allot/budgets.json), written beside the target
// and renamed over it.
class BudgetFile : public BudgetStore {
  public:
    explicit BudgetFile(QString path = {});

    Outcome load(Budgets &budgets) const override;
    Outcome save(const Budgets &budgets) override;

  private:
    QString m_path;
};
