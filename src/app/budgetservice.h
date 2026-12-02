#pragma once

#include "domain/budget_store.h"
#include "domain/budgets.h"

#include <QJsonObject>
#include <QString>
#include <functional>

// What one change to the budgets did.
struct BudgetEdit {
    QString error;         // empty on success
    bool changed = false;  // false: the change left the budgets as they were, and nothing was stored
    QJsonObject before;    // the budgets as they were, to undo with
    [[nodiscard]] bool ok() const { return error.isEmpty(); }
};

struct MergeEdit {
    BudgetEdit edit;
    bool bothBudgeted = false;  // the project and its target each had a budget
    QString root;               // the project the usage is counted under now
    QString governing;          // whose budget entry applies to it; empty when none
};

// Changes the budgets, names and merges: every change loads them, applies the
// rule, and stores them back, so no caller edits the file's contents itself.
class BudgetService {
  public:
    explicit BudgetService(BudgetStore &store) : m_store(store) {}

    Outcome load(Budgets &budgets) const { return m_store.load(budgets); }
    // Replaces a project's whole budget; an empty one removes it. A merged
    // project's budget is the target's, so it is refused there.
    BudgetEdit setBudget(const QString &project, const Budget &budget);
    // Changes only the given windows' shares of a project's budget (a negative
    // share removes that window's), keeping its shares in every other window.
    BudgetEdit changeShares(const QString &project, const QMap<QString, double> &shares);
    BudgetEdit clearBudget(const QString &project);
    // The default budget, held by every project without a budget of its own,
    // changes like a project's: only the given windows' shares (a negative
    // one removes that window's), and clearDefault removes it whole.
    BudgetEdit changeDefault(const QMap<QString, double> &shares);
    BudgetEdit clearDefault();
    // The plan-wide reserve, the same way: percent of a window held back.
    BudgetEdit changeReserve(const QMap<QString, double> &shares);
    BudgetEdit clearReserve();
    // Both at once, as one change (one undo step): the window edits them together.
    BudgetEdit changeLimits(const QMap<QString, double> &defaultShares, const QMap<QString, double> &reserveShares);
    // Marks a project as one that may use the reserve, or takes the mark
    // away. A merged project is the target's, so it is refused there.
    BudgetEdit setReserveUser(const QString &project, bool allowed);
    // An empty name goes back to the folder name. A merged project is named
    // through its target.
    BudgetEdit rename(const QString &project, const QString &name);
    // FROM's usage, history and budget count under INTO; INTO's budget wins
    // when both have one.
    MergeEdit merge(const QString &from, const QString &into);
    BudgetEdit unmerge(const QString &from);
    // Puts back the budgets of an earlier BudgetEdit::before (undo and redo).
    BudgetEdit restore(const QJsonObject &snapshot);

  private:
    // Loads, runs the change (which returns an error, or nothing), and stores
    // the result when it differs.
    BudgetEdit edit(const std::function<QString(Budgets &)> &change);

    BudgetStore &m_store;
};
