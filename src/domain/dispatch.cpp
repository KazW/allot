#include "domain/dispatch.h"

#include "domain/contract.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

namespace {
constexpr std::array<std::pair<Priority, std::string_view>, 4> PriorityNames{{
    {Priority::Low, "low"},
    {Priority::Normal, "normal"},
    {Priority::High, "high"},
    {Priority::Critical, "critical"},
}};

constexpr std::array<std::pair<BudgetVerdict, std::string_view>, 4> VerdictNames{{
    {BudgetVerdict::Ok, "ok"},
    {BudgetVerdict::Near, "near"},
    {BudgetVerdict::Over, "over"},
    {BudgetVerdict::Reserve, "reserve"},
}};

// Where a project stands in one window: the reserve first, then its budget.
BudgetVerdict projectVerdict(const ProjectUsage &project, const std::string &window) {
    // A window is asked about by its id.
    ALLOT_EXPECT(!window.empty());
    const WindowUsage u = project.usage(window);
    if (u.reserve == "reached")
        return BudgetVerdict::Reserve;
    const std::string_view budget = u.budgetState();
    if (budget == "over")
        return BudgetVerdict::Over;
    return budget == "near" || u.reserve == "near" ? BudgetVerdict::Near : BudgetVerdict::Ok;
}

// Where work of no project stands in one window: only the reserve holds it.
BudgetVerdict planVerdict(const WindowState &window) {
    // The window is one a provider declared.
    ALLOT_EXPECT(!window.spec.id.empty());
    const std::string_view reserve = window.reserveState();
    if (reserve == "reached")
        return BudgetVerdict::Reserve;
    return reserve == "near" ? BudgetVerdict::Near : BudgetVerdict::Ok;
}
}  // namespace

std::optional<Priority> priorityNamed(std::string_view name) {
    const auto *const found = std::find_if(PriorityNames.cbegin(), PriorityNames.cend(),
                                           [name](const auto &entry) { return entry.second == name; });
    return found != PriorityNames.cend() ? std::optional<Priority>(found->first) : std::nullopt;
}

std::string_view priorityName(Priority priority) {
    const auto *const found = std::find_if(PriorityNames.cbegin(), PriorityNames.cend(),
                                           [priority](const auto &entry) { return entry.first == priority; });
    // Every priority has its name.
    ALLOT_EXPECT(found != PriorityNames.cend());
    return found->second;
}

std::string_view verdictName(BudgetVerdict verdict) {
    const auto *const found = std::find_if(VerdictNames.cbegin(), VerdictNames.cend(),
                                           [verdict](const auto &entry) { return entry.first == verdict; });
    // Every verdict has its name.
    ALLOT_EXPECT(found != VerdictNames.cend());
    return found->second;
}

bool dispatchAllowed(BudgetVerdict verdict, Priority priority) {
    bool allowed = priority == Priority::High || priority == Priority::Critical;
    if (verdict == BudgetVerdict::Ok)
        allowed = true;
    else if (verdict == BudgetVerdict::Near)
        allowed = priority != Priority::Low;
    // Nothing holds critical work, and nothing holds any work within budget.
    ALLOT_EXPECT(allowed || priority != Priority::Critical);
    ALLOT_EXPECT(allowed || verdict != BudgetVerdict::Ok);
    return allowed;
}

std::vector<const WindowState *> dispatchWindows(const Report &report, const std::string &group) {
    std::vector<const WindowState *> found;
    found.reserve(report.windows.size());
    for (const WindowState &w : report.windows)
        if (w.spec.counts(group))
            found.push_back(&w);
    if (found.empty() && group.empty())
        std::transform(report.windows.cbegin(), report.windows.cend(), std::back_inserter(found),
                       [](const WindowState &w) { return &w; });
    // Each window once, at most every one; without a group, some window when there are any.
    ALLOT_EXPECT(found.size() <= report.windows.size());
    ALLOT_EXPECT(!found.empty() || !group.empty() || report.windows.empty());
    return found;
}

DispatchDecision decideDispatch(const Report &report, const ProjectUsage *project, const DispatchQuery &query) {
    DispatchDecision decision;
    decision.priority = query.priority;
    decision.fresh = query.fresh;
    for (const WindowState *w : dispatchWindows(report, query.group)) {
        const BudgetVerdict verdict = project ? projectVerdict(*project, w->spec.id) : planVerdict(*w);
        if (verdict == BudgetVerdict::Ok || verdict < decision.verdict)
            continue;
        if (verdict > decision.verdict) {
            decision.verdict = verdict;
            decision.windows.clear();
            decision.resetsAt = 0;
        }
        decision.windows.push_back(w->spec.id);
        decision.resetsAt = std::max(decision.resetsAt, w->resetsAt);
    }
    // On stale readings the check fails open; critical work always runs.
    decision.allow = !query.fresh || dispatchAllowed(decision.verdict, query.priority);
    // Only a verdict that isn't ok has windows behind it.
    ALLOT_EXPECT(decision.windows.empty() == (decision.verdict == BudgetVerdict::Ok));
    ALLOT_EXPECT(decision.allow || query.priority != Priority::Critical);
    ALLOT_EXPECT(decision.resetsAt >= 0);
    return decision;
}

DispatchDecision decideByLimit(bool limited, std::int64_t retryAt, Priority priority) {
    ALLOT_EXPECT(limited == (retryAt > 0));
    DispatchDecision decision;
    decision.priority = priority;
    decision.limited = limited;
    decision.allow = !limited;
    decision.fresh = limited;
    decision.verdict = limited ? BudgetVerdict::Over : BudgetVerdict::Ok;
    decision.resetsAt = limited ? retryAt : 0;
    // Only a limit holds it, and that holds every priority.
    ALLOT_EXPECT(decision.allow == (decision.verdict == BudgetVerdict::Ok));
    return decision;
}
