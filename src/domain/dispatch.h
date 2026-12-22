#pragma once

#include "domain/report.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Whether a dispatcher may start more work for a project on one account: the
// budget hook's rule (a project's own or the default budget, and the plan's
// reserve) with a priority on top, so urgent work goes on where routine work
// waits.

// How much the work matters, lowest first.
enum class Priority : std::uint8_t { Low, Normal, High, Critical };

// Where the project stands, best first: within its budgets; near one or the
// reserve; over one; or held by the plan's reserve.
enum class BudgetVerdict : std::uint8_t { Ok, Near, Over, Reserve };

// "low", "normal", "high", "critical"; none for any other name.
[[nodiscard]] std::optional<Priority> priorityNamed(std::string_view name);
[[nodiscard]] std::string_view priorityName(Priority priority);
// "ok", "near", "over", "reserve".
[[nodiscard]] std::string_view verdictName(BudgetVerdict verdict);

// Whether work of a priority may start at a verdict, on fresh readings: near
// holds low; over and the reserve hold low and normal; critical always runs.
[[nodiscard]] bool dispatchAllowed(BudgetVerdict verdict, Priority priority);

struct DispatchQuery {
    Priority priority = Priority::Normal;
    // The model family the work runs on: only the windows that count it are
    // looked at (WindowSpec::counts). Empty: the windows of every model, or
    // all of them when the provider has none of those.
    std::string group;
    // Whether the account's readings are recent enough to go by. On stale
    // ones every priority may start: the check fails open.
    bool fresh = false;
};

struct DispatchDecision {
    BudgetVerdict verdict = BudgetVerdict::Ok;
    Priority priority = Priority::Normal;
    bool allow = true;
    bool fresh = false;
    std::int64_t resetsAt = 0;         // the latest reset of the windows behind the verdict; 0: none or not known
    std::vector<std::string> windows;  // the windows behind the verdict, in the provider's order; none when ok
    // Only for an account whose plan reports no percentages: whether it is at its limit.
    std::optional<bool> limited = std::nullopt;
};

// The windows a check of `group` looks at, in the report's order.
[[nodiscard]] std::vector<const WindowState *> dispatchWindows(const Report &report, const std::string &group);

// The decision for a project in an account's report. With no project (work
// that isn't any project's, or a project with no row in the report), only the
// plan's reserve holds it. The worst window decides; a reserve user is never
// held by the reserve (its usage has no reserve state).
[[nodiscard]] DispatchDecision decideDispatch(const Report &report, const ProjectUsage *project,
                                              const DispatchQuery &query);

// The decision for an account whose plan reports no percentages, only the
// limits it hits: at its limit nothing may start, whatever its priority, until
// `retryAt` (0 when it isn't). Otherwise anything may, as on stale readings.
[[nodiscard]] DispatchDecision decideByLimit(bool limited, std::int64_t retryAt, Priority priority);
