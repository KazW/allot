#include "app/budgetservice.h"

BudgetEdit BudgetService::edit(const std::function<QString(Budgets &)> &change) {
    BudgetEdit result;
    Budgets budgets;
    if (const Outcome loaded = m_store.load(budgets); !loaded.ok()) {
        result.error = loaded.error;
        return result;
    }
    result.before = budgets.toJson();
    result.error = change(budgets);
    if (!result.ok())
        return result;
    if (budgets.toJson() == result.before)
        return result;
    if (const Outcome saved = m_store.save(budgets); !saved.ok()) {
        result.error = saved.error;
        return result;
    }
    result.changed = true;
    return result;
}

BudgetEdit BudgetService::setBudget(const QString &project, const Budget &budget) {
    return edit([&](Budgets &b) {
        if (b.merges().contains(project))
            return project + " is merged into " + b.resolve(project) + "; set the budget there";
        b.set(project, budget);
        return QString();
    });
}

BudgetEdit BudgetService::changeShares(const QString &project, const QMap<QString, double> &shares) {
    return edit([&](Budgets &b) {
        if (b.merges().contains(project))
            return project + " is merged into " + b.resolve(project) + "; set the budget there";
        Budget budget = b.get(project);
        for (auto it = shares.begin(); it != shares.end(); ++it)
            budget.setShare(it.key(), it.value());
        b.set(project, budget);
        return QString();
    });
}

BudgetEdit BudgetService::clearBudget(const QString &project) {
    return edit([&](Budgets &b) {
        b.clear(project);
        return QString();
    });
}

BudgetEdit BudgetService::rename(const QString &project, const QString &name) {
    return edit([&](Budgets &b) {
        if (b.merges().contains(project))
            return project + " is merged into " + b.resolve(project) + "; rename that project instead";
        b.setName(project, name);
        return QString();
    });
}

MergeEdit BudgetService::merge(const QString &from, const QString &into) {
    MergeEdit result;
    result.edit = edit([&](Budgets &b) {
        result.bothBudgeted = b.get(from).isSet() && b.effective(into).isSet();
        QString error;
        if (!b.merge(from, into, &error))
            return error;
        result.root = b.resolve(into);
        result.governing = b.governing(result.root);
        return QString();
    });
    return result;
}

BudgetEdit BudgetService::unmerge(const QString &from) {
    return edit([&](Budgets &b) {
        b.unmerge(from);
        return QString();
    });
}

BudgetEdit BudgetService::restore(const QJsonObject &snapshot) {
    return edit([&](Budgets &b) {
        b.fromJson(snapshot);
        return QString();
    });
}
