#pragma once

#include "domain/budget_store.h"
#include "domain/budgets.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>

// Why a change to the budgets failed, as a code and what it names: the edge
// words it (and translates it).
struct BudgetError {
    enum class Kind : std::uint8_t {
        None,
        Storage,           // the budgets can't be read or written; text is the store's own message
        MergedBudget,      // project is merged into other, so its budget is set there
        MergedReserveUse,  // the same for the mark that lets it use the reserve
        MergedRename,      // the same for its name
        MergeItself,       // project can't be merged into itself
        MergeLoop,         // project is already merged into other, so the other way would loop
    };
    Kind kind = Kind::None;
    std::string project, other, text;
};

// What one change to the budgets did.
struct BudgetEdit {
    BudgetError error;     // kind None on success
    bool changed = false;  // false: the change left the budgets as they were, and nothing was stored
    Budgets before;        // the budgets as they were, to undo with
    [[nodiscard]] bool ok() const { return error.kind == BudgetError::Kind::None; }
};

struct MergeEdit {
    BudgetEdit edit;
    bool bothBudgeted = false;  // the project and its target each had a budget
    std::string root;           // the project the usage is counted under now
    std::string governing;      // whose budget entry applies to it; empty when none
};

// Window ids and the shares to set in them; a negative share removes that window's.
using ShareChanges = std::map<std::string, double>;

// Changes the budgets, names and merges: every change loads them, applies the
// rule, and stores them back, so no caller edits the file's contents itself.
class BudgetService {
  public:
    explicit BudgetService(BudgetStore &store) : m_store(store) {}

    Outcome load(Budgets &budgets) const { return m_store.load(budgets); }
    // Replaces a project's whole budget; an empty one removes it. A merged
    // project's budget is the target's, so it is refused there.
    BudgetEdit setBudget(const std::string &project, const Budget &budget);
    // Changes only the given windows' shares of a project's budget (a negative
    // share removes that window's), keeping its shares in every other window.
    BudgetEdit changeShares(const std::string &project, const ShareChanges &shares);
    BudgetEdit clearBudget(const std::string &project);
    // The default budget, held by every project without a budget of its own,
    // changes like a project's: only the given windows' shares (a negative
    // one removes that window's), and clearDefault removes it whole.
    BudgetEdit changeDefault(const ShareChanges &shares);
    BudgetEdit clearDefault();
    // The plan-wide reserve, the same way: percent of a window held back.
    BudgetEdit changeReserve(const ShareChanges &shares);
    BudgetEdit clearReserve();
    // Both at once, as one change (one undo step): the window edits them together.
    BudgetEdit changeLimits(const ShareChanges &defaultShares, const ShareChanges &reserveShares);
    // Marks a project as one that may use the reserve, or takes the mark
    // away. A merged project is the target's, so it is refused there.
    BudgetEdit setReserveUser(const std::string &project, bool allowed);
    // An empty name goes back to the folder name. A merged project is named
    // through its target.
    BudgetEdit rename(const std::string &project, const std::string &name);
    // FROM's usage, history and budget count under INTO; INTO's budget wins
    // when both have one.
    MergeEdit merge(const std::string &from, const std::string &into);
    BudgetEdit unmerge(const std::string &from);
    // Puts back the budgets of an earlier BudgetEdit::before (undo and redo).
    BudgetEdit restore(const Budgets &snapshot);

  private:
    // Loads, runs the change (which returns an error, or nothing), and stores
    // the result when it differs.
    BudgetEdit edit(const std::function<BudgetError(Budgets &)> &change);

    BudgetStore &m_store;
};
