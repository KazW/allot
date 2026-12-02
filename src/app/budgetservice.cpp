#include "app/budgetservice.h"

#include <string>

BudgetEdit BudgetService::edit(const std::function<BudgetError(Budgets &)> &change) {
    BudgetEdit result;
    Budgets budgets;
    if (const Outcome loaded = m_store.load(budgets); !loaded.ok()) {
        result.error = {BudgetError::Kind::Storage, {}, {}, loaded.error};
        return result;
    }
    result.before = budgets;
    result.error = change(budgets);
    if (!result.ok())
        return result;
    if (budgets == result.before)
        return result;
    if (const Outcome saved = m_store.save(budgets); !saved.ok()) {
        result.error = {BudgetError::Kind::Storage, {}, {}, saved.error};
        return result;
    }
    result.changed = true;
    return result;
}

BudgetEdit BudgetService::setBudget(const std::string &project, const Budget &budget) {
    return edit([&](Budgets &b) -> BudgetError {
        if (b.merges().count(project) > 0)
            return {BudgetError::Kind::MergedBudget, project, b.resolve(project), {}};
        b.set(project, budget);
        return {};
    });
}

BudgetEdit BudgetService::changeShares(const std::string &project, const ShareChanges &shares) {
    return edit([&](Budgets &b) -> BudgetError {
        if (b.merges().count(project) > 0)
            return {BudgetError::Kind::MergedBudget, project, b.resolve(project), {}};
        // From what the user sees: a project without a budget of its own
        // is governed by the one it was merged with.
        Budget budget = b.effective(project);
        for (const auto &[window, percent] : shares)
            budget.setShare(window, percent);
        b.set(project, budget);
        return {};
    });
}

BudgetEdit BudgetService::clearBudget(const std::string &project) {
    return edit([&](Budgets &b) -> BudgetError {
        b.clear(project);
        return {};
    });
}

BudgetEdit BudgetService::changeDefault(const ShareChanges &shares) {
    return edit([&](Budgets &b) -> BudgetError {
        Budget budget = b.defaultBudget();
        for (const auto &[window, percent] : shares)
            budget.setShare(window, percent);
        b.setDefaultBudget(budget);
        return {};
    });
}

BudgetEdit BudgetService::clearDefault() {
    return edit([&](Budgets &b) -> BudgetError {
        b.setDefaultBudget({});
        return {};
    });
}

BudgetEdit BudgetService::changeReserve(const ShareChanges &shares) {
    return edit([&](Budgets &b) -> BudgetError {
        Budget reserve = b.reserve();
        for (const auto &[window, percent] : shares)
            reserve.setShare(window, percent);
        b.setReserve(reserve);
        return {};
    });
}

BudgetEdit BudgetService::clearReserve() {
    return edit([&](Budgets &b) -> BudgetError {
        b.setReserve({});
        return {};
    });
}

BudgetEdit BudgetService::changeLimits(const ShareChanges &defaultShares, const ShareChanges &reserveShares) {
    return edit([&](Budgets &b) -> BudgetError {
        Budget budget = b.defaultBudget();
        for (const auto &[window, percent] : defaultShares)
            budget.setShare(window, percent);
        b.setDefaultBudget(budget);
        Budget reserve = b.reserve();
        for (const auto &[window, percent] : reserveShares)
            reserve.setShare(window, percent);
        b.setReserve(reserve);
        return {};
    });
}

BudgetEdit BudgetService::setReserveUser(const std::string &project, bool allowed) {
    return edit([&](Budgets &b) -> BudgetError {
        if (b.merges().count(project) > 0)
            return {BudgetError::Kind::MergedReserveUse, project, b.resolve(project), {}};
        b.setReserveUser(project, allowed);
        return {};
    });
}

BudgetEdit BudgetService::rename(const std::string &project, const std::string &name) {
    return edit([&](Budgets &b) -> BudgetError {
        if (b.merges().count(project) > 0)
            return {BudgetError::Kind::MergedRename, project, b.resolve(project), {}};
        b.setName(project, name);
        return {};
    });
}

MergeEdit BudgetService::merge(const std::string &from, const std::string &into) {
    MergeEdit result;
    result.edit = edit([&](Budgets &b) -> BudgetError {
        result.bothBudgeted = b.get(from).isSet() && b.effective(into).isSet();
        MergeRefusal refusal = MergeRefusal::None;
        if (!b.merge(from, into, &refusal))
            return {refusal == MergeRefusal::Itself ? BudgetError::Kind::MergeItself : BudgetError::Kind::MergeLoop,
                    from,
                    into,
                    {}};
        result.root = b.resolve(into);
        result.governing = b.governing(result.root);
        return {};
    });
    return result;
}

BudgetEdit BudgetService::unmerge(const std::string &from) {
    return edit([&](Budgets &b) -> BudgetError {
        b.unmerge(from);
        return {};
    });
}

BudgetEdit BudgetService::restore(const Budgets &snapshot) {
    return edit([&](Budgets &b) -> BudgetError {
        b = snapshot;
        return {};
    });
}
