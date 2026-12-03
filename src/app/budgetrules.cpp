#include "app/budgetrules.h"

#include "domain/contract.h"

#include <string>
#include <string_view>
#include <vector>

namespace {
// The ruling for a window where the project's own or default budget is near or over.
Ruling budgetRuling(const WindowSpec &w, const WindowUsage &u, const std::string &project) {
    // The state only says near or over for a window with a budget and an estimate.
    ALLOT_EXPECT(u.budget >= 0);
    ALLOT_EXPECT(u.percent >= 0);
    Ruling r;
    r.rule = u.budgetDefault ? Ruling::Rule::Default : Ruling::Rule::Own;
    r.window = w.id;
    r.blocked = u.budgetState() == "over";
    r.project = project;
    r.limitName = w.limitName;
    r.used = u.percent;
    r.limit = u.budget;
    // The flag names the window whose number is the budget: the
    // primary one when this window follows it.
    r.flag = u.budgetFollows.empty() ? w.id : u.budgetFollows;
    return r;
}

// The ruling for a window where the plan's reserve is near or reached.
Ruling reserveRuling(const WindowSpec &w, const WindowUsage &u, const WindowState &state, const std::string &project) {
    // A reserve is only near or reached where one is held and the plan's level is known.
    ALLOT_EXPECT(state.reserve >= 0);
    ALLOT_EXPECT(state.current >= 0);
    Ruling r;
    r.rule = Ruling::Rule::Reserve;
    r.window = w.id;
    r.blocked = u.reserve == "reached";
    r.project = project;
    r.limitName = w.limitName;
    r.used = state.current;
    r.limit = state.reserve;
    r.flag = state.reserveFollows.empty() ? w.id : state.reserveFollows;
    return r;
}
}  // namespace

std::vector<Ruling> BudgetRules::judge(const ProviderInfo &provider, const Report &report,
                                       const ProjectUsage &project) {
    std::vector<Ruling> found;
    // Each window can give a budget ruling and a reserve ruling.
    found.reserve(provider.windows.size() * 2);
    for (const WindowSpec &w : provider.windows) {
        const WindowUsage u = project.usage(w.id);
        const WindowState *state = report.window(w.id);
        const std::string_view budgetState = u.budgetState();
        if (budgetState == "over" || budgetState == "near")
            found.push_back(budgetRuling(w, u, project.path));
        if (state && (u.reserve == "reached" || u.reserve == "near"))
            found.push_back(reserveRuling(w, u, *state, project.path));
    }
    // At most a budget ruling and a reserve ruling for each window.
    ALLOT_EXPECT(found.size() <= provider.windows.size() * 2);
    return found;
}
