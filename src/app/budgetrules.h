#pragma once

#include "domain/provider.h"
#include "domain/report.h"

#include <cstdint>
#include <string>
#include <vector>

// Which rule holds a project in a window, as facts. The decisions are the
// report's (WindowUsage::state, the reserve); the edge words them (what the
// hook tells the agent, and what the MCP server and the status line report:
// see rulingtext.h).
struct Ruling {
    enum class Rule : std::uint8_t { Own, Default, Reserve };
    Rule rule = Rule::Own;  // own budget, default budget, or the plan's reserve
    std::string window;     // the window id
    bool blocked = false;   // over (or the reserve reached); otherwise near
    std::string project;    // the project's path
    std::string limitName;  // what the provider calls the window's limit
    double used = 0;        // percent of the plan used: the project's, or for the reserve the plan's
    double limit = 0;       // the budget, or for the reserve the part held back
    std::string flag;       // the window whose number changes the rule: the primary one when this follows it
};

class BudgetRules {
  public:
    // Every window where the project is near or over a limit, in the
    // provider's order; a window can name two rules (a budget and the reserve).
    static std::vector<Ruling> judge(const ProviderInfo &provider, const Report &report, const ProjectUsage &project);
};
