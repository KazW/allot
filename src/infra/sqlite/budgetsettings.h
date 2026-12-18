#pragma once

#include "domain/budget_store.h"

#include <QString>

class SqliteStore;

// The budgets, names, merges and reserve, kept in the database's settings as
// one document (the JSON the budgets file held), so they are written whole and
// can change while allot runs. A budgets file (~/.config/allot/budgets.json)
// that is there when they are read is taken in, replacing what was stored, and
// moved aside to budgets.json.imported: that is how an older allot's file
// moves over, and how budgets written by hand still arrive.
class BudgetSettings : public BudgetStore {
  public:
    explicit BudgetSettings(QString importPath = {});
    // Takes in no file: for the hub, whose budgets are set only through its database.
    struct NoImport {};
    explicit BudgetSettings(NoImport /*none*/) {}

    // The database to keep them in; none (the default) until it is open,
    // and every load and save fails until then.
    void attach(SqliteStore *database) { m_store = database; }

    Outcome load(Budgets &budgets) const override;
    Outcome save(const Budgets &budgets) override;

  private:
    // Takes in a budgets file when there is one. Fails, leaving the file and
    // the stored budgets as they were, when it can't be read or stored.
    [[nodiscard]] Outcome importFile() const;
    [[nodiscard]] Outcome store(const Budgets &budgets) const;

    QString m_importPath;  // empty: no file is taken in
    SqliteStore *m_store = nullptr;
};
