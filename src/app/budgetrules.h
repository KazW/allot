#pragma once

#include "domain/provider.h"
#include "domain/report.h"

#include <QString>
#include <QVector>

// Which rule holds a project in a window, and what to say about it: what the
// hook tells the agent, and what the MCP server and the status line report.
// The decisions are the report's (WindowUsage::state, the reserve); this
// words them.
struct Ruling {
    QString rule;          // "own" budget, "default" budget, or "reserve"
    QString window;        // the window id
    bool blocked = false;  // over (or the reserve reached); otherwise near
    QString measure;       // "~22.0% of the plan's weekly limit used, budget 15.0%"
    QString advice;        // how to change the rule
};

class BudgetRules {
  public:
    // Every window where the project is near or over a limit, in the
    // provider's order; a window can name two rules (a budget and the reserve).
    static QVector<Ruling> judge(const ProviderInfo &provider, const Report &report, const ProjectUsage &project);
    // One sentence for the agent: blocked rulings when there are any (those
    // are what stops the prompt), else the near ones. Empty when none.
    static QString sentence(const ProjectUsage &project, const QVector<Ruling> &rulings, bool blocked);
};
