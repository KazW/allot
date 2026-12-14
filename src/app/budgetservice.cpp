#include "app/budgetservice.h"

#include "domain/contract.h"

#include <algorithm>
#include <string>

BudgetEdit BudgetService::edit(const std::function<BudgetError(Budgets &)> &change) {
    // Calling an empty function would not return.
    ALLOT_EXPECT(static_cast<bool>(change));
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
    // What is stored never holds a merge loop, which a load would have to drop.
    ALLOT_EXPECT(std::all_of(budgets.merges().cbegin(), budgets.merges().cend(), [&budgets](const auto &link) {
        return link.first != link.second && budgets.resolve(link.second) != link.first;
    }));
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
        // A budget with a share is stored whole; an empty one removes the entry.
        ALLOT_EXPECT(b.get(project).isSet() == budget.isSet());
        ALLOT_EXPECT(b.get(project).shares.size() == budget.shares.size());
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
        // Only the windows named change: the project keeps what it had in the others.
        ALLOT_EXPECT(b.get(project).isSet() == budget.isSet());
        ALLOT_EXPECT(b.get(project).shares.size() == budget.shares.size());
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
        ALLOT_EXPECT(b.defaultBudget().isSet() == budget.isSet());
        ALLOT_EXPECT(b.defaultBudget().shares.size() == budget.shares.size());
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
        ALLOT_EXPECT(b.reserve().isSet() == reserve.isSet());
        ALLOT_EXPECT(b.reserve().shares.size() == reserve.shares.size());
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
        // Both are stored, as one change.
        ALLOT_EXPECT(b.defaultBudget().shares.size() == budget.shares.size());
        ALLOT_EXPECT(b.reserve().shares.size() == reserve.shares.size());
        return {};
    });
}

BudgetEdit BudgetService::setReserveUser(const std::string &project, bool allowed) {
    return edit([&](Budgets &b) -> BudgetError {
        if (b.merges().count(project) > 0)
            return {BudgetError::Kind::MergedReserveUse, project, b.resolve(project), {}};
        b.setReserveUser(project, allowed);
        // The mark is what was asked for, and the list stays sorted.
        ALLOT_EXPECT(b.isReserveUser(project) == allowed);
        ALLOT_EXPECT(std::is_sorted(b.reserveUsers().cbegin(), b.reserveUsers().cend()));
        return {};
    });
}

BudgetEdit BudgetService::rename(const std::string &project, const std::string &name) {
    return edit([&](Budgets &b) -> BudgetError {
        if (b.merges().count(project) > 0)
            return {BudgetError::Kind::MergedRename, project, b.resolve(project), {}};
        b.setName(project, name);
        // The name kept is the one given, trimmed; a blank one goes back to the folder's.
        ALLOT_EXPECT(b.name(project).size() <= name.size());
        ALLOT_EXPECT(name.find(b.name(project)) != std::string::npos);
        return {};
    });
}

MergeEdit BudgetService::merge(const std::string &from, const std::string &into) {
    MergeEdit result;
    result.edit = edit([&](Budgets &b) -> BudgetError {
        result.bothBudgeted = b.get(from).isSet() && b.effective(into).isSet();
        if (const std::optional<MergeRefusal> refusal = b.merge(from, into))
            return {*refusal == MergeRefusal::Itself ? BudgetError::Kind::MergeItself : BudgetError::Kind::MergeLoop,
                    from,
                    into,
                    {}};
        result.root = b.resolve(into);
        result.governing = b.governing(result.root);
        // The project now counts under the root of the one it joined, whose budget may be another's.
        ALLOT_EXPECT(b.resolve(from) == result.root);
        ALLOT_EXPECT(result.governing.empty() || b.resolve(result.governing) == result.root);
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

BudgetEdit BudgetService::rekey(const std::function<std::string(const std::string &)> &keyOf) {
    return edit([&](Budgets &b) -> BudgetError {
        std::map<std::string, std::string> keys;
        for (const std::string &project : b.mentioned())
            if (!project.empty() && project.front() == '/')
                keys.insert_or_assign(project, keyOf(project));
        if (!keys.empty())
            b.rekey(keys);
        return {};
    });
}

BudgetEdit BudgetService::restore(const Budgets &snapshot) {
    return edit([&](Budgets &b) -> BudgetError {
        b = snapshot;
        return {};
    });
}
