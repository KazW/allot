#include "app/budgetrules.h"

#include "domain/contract.h"

#include <string>
#include <string_view>
#include <vector>

std::vector<Ruling> BudgetRules::judge(const ProviderInfo &provider, const Report &report,
                                       const ProjectUsage &project) {
    std::vector<Ruling> found;
    // Each window can give a budget ruling and a reserve ruling.
    found.reserve(provider.windows.size() * 2);
    for (const WindowSpec &w : provider.windows) {
        const WindowUsage u = project.usage(w.id);
        const WindowState *state = report.window(w.id);
        const std::string_view budgetState = u.budgetState();
        if (budgetState == "over" || budgetState == "near") {
            // The state only says so for a window with a budget and an estimate.
            ALLOT_EXPECT(u.budget >= 0 && u.percent >= 0);
            Ruling r;
            r.rule = u.budgetDefault ? Ruling::Rule::Default : Ruling::Rule::Own;
            r.window = w.id;
            r.blocked = budgetState == "over";
            r.project = project.path;
            r.limitName = w.limitName;
            r.used = u.percent;
            r.limit = u.budget;
            // The flag names the window whose number is the budget: the
            // primary one when this window follows it.
            r.flag = u.budgetFollows.empty() ? w.id : u.budgetFollows;
            found.push_back(r);
        }
        if (state && (u.reserve == "reached" || u.reserve == "near")) {
            // A reserve is only near or reached where one is held and the plan's level is known.
            ALLOT_EXPECT(state->reserve >= 0 && state->current >= 0);
            Ruling r;
            r.rule = Ruling::Rule::Reserve;
            r.window = w.id;
            r.blocked = u.reserve == "reached";
            r.project = project.path;
            r.limitName = w.limitName;
            r.used = state->current;
            r.limit = state->reserve;
            r.flag = state->reserveFollows.empty() ? w.id : state->reserveFollows;
            found.push_back(r);
        }
    }
    // At most a budget ruling and a reserve ruling for each window.
    ALLOT_EXPECT(found.size() <= provider.windows.size() * 2);
    return found;
}
