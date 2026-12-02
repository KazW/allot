#include "app/budgetservice.h"
#include "qtstd.h"

#include <QCoreApplication>

BudgetEdit BudgetService::edit(const std::function<QString(Budgets &)> &change) {
    BudgetEdit result;
    Budgets budgets;
    if (const Outcome loaded = m_store.load(budgets); !loaded.ok()) {
        result.error = toQt(loaded.error);
        return result;
    }
    result.before = budgets.toJson();
    result.error = change(budgets);
    if (!result.ok())
        return result;
    if (budgets.toJson() == result.before)
        return result;
    if (const Outcome saved = m_store.save(budgets); !saved.ok()) {
        result.error = toQt(saved.error);
        return result;
    }
    result.changed = true;
    return result;
}

BudgetEdit BudgetService::setBudget(const QString &project, const Budget &budget) {
    return edit([&](Budgets &b) {
        if (b.merges().contains(project))
            return QCoreApplication::translate("BudgetService", "%1 is merged into %2; set the budget there")
                .arg(project, b.resolve(project));
        b.set(project, budget);
        return QString();
    });
}

BudgetEdit BudgetService::changeShares(const QString &project, const QMap<QString, double> &shares) {
    return edit([&](Budgets &b) {
        if (b.merges().contains(project))
            return QCoreApplication::translate("BudgetService", "%1 is merged into %2; set the budget there")
                .arg(project, b.resolve(project));
        // From what the user sees: a project without a budget of its own
        // is governed by the one it was merged with.
        Budget budget = b.effective(project);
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

BudgetEdit BudgetService::changeDefault(const QMap<QString, double> &shares) {
    return edit([&](Budgets &b) {
        Budget budget = b.defaultBudget();
        for (auto it = shares.begin(); it != shares.end(); ++it)
            budget.setShare(it.key(), it.value());
        b.setDefaultBudget(budget);
        return QString();
    });
}

BudgetEdit BudgetService::clearDefault() {
    return edit([&](Budgets &b) {
        b.setDefaultBudget({});
        return QString();
    });
}

BudgetEdit BudgetService::changeReserve(const QMap<QString, double> &shares) {
    return edit([&](Budgets &b) {
        Budget reserve = b.reserve();
        for (auto it = shares.begin(); it != shares.end(); ++it)
            reserve.setShare(it.key(), it.value());
        b.setReserve(reserve);
        return QString();
    });
}

BudgetEdit BudgetService::clearReserve() {
    return edit([&](Budgets &b) {
        b.setReserve({});
        return QString();
    });
}

BudgetEdit BudgetService::changeLimits(const QMap<QString, double> &defaultShares,
                                       const QMap<QString, double> &reserveShares) {
    return edit([&](Budgets &b) {
        Budget budget = b.defaultBudget();
        for (auto it = defaultShares.begin(); it != defaultShares.end(); ++it)
            budget.setShare(it.key(), it.value());
        b.setDefaultBudget(budget);
        Budget reserve = b.reserve();
        for (auto it = reserveShares.begin(); it != reserveShares.end(); ++it)
            reserve.setShare(it.key(), it.value());
        b.setReserve(reserve);
        return QString();
    });
}

BudgetEdit BudgetService::setReserveUser(const QString &project, bool allowed) {
    return edit([&](Budgets &b) {
        if (b.merges().contains(project))
            return QCoreApplication::translate("BudgetService", "%1 is merged into %2; set the reserve use there")
                .arg(project, b.resolve(project));
        b.setReserveUser(project, allowed);
        return QString();
    });
}

BudgetEdit BudgetService::rename(const QString &project, const QString &name) {
    return edit([&](Budgets &b) {
        if (b.merges().contains(project))
            return QCoreApplication::translate("BudgetService", "%1 is merged into %2; rename that project instead")
                .arg(project, b.resolve(project));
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
