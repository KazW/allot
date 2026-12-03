#pragma once

#include "app/budgetservice.h"
#include "qtstd.h"

#include <QCoreApplication>
#include <QString>

// What a failed budget change says to a person, in their language. The core
// reports a code and the projects it names; this is the edge's wording.
inline QString budgetErrorText(const BudgetError &error) {
    const QString project = toQt(error.project);
    const QString other = toQt(error.other);
    using Kind = BudgetError::Kind;
    switch (error.kind) {
    case Kind::None:
        return {};
    case Kind::Storage:
        return toQt(error.text);
    case Kind::MergedBudget:
        return QCoreApplication::translate("BudgetService", "%1 is merged into %2; set the budget there")
            .arg(project, other);
    case Kind::MergedReserveUse:
        return QCoreApplication::translate("BudgetService", "%1 is merged into %2; set the reserve use there")
            .arg(project, other);
    case Kind::MergedRename:
        return QCoreApplication::translate("BudgetService", "%1 is merged into %2; rename that project instead")
            .arg(project, other);
    case Kind::MergeItself:
        return QCoreApplication::translate("BudgetService", "%1 can't be merged into itself").arg(project);
    case Kind::MergeLoop:
        return QCoreApplication::translate("BudgetService",
                                           "%1 is already merged into %2 (directly or through other merges), so "
                                           "merging it the other way would make a loop")
            .arg(other, project);
    }
    return {};
}
