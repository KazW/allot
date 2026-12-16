#include "infra/claude/provider.h"

#include "infra/claude/paths.h"
#include "infra/claude/readings.h"
#include "qtstd.h"

#include <cstdint>

namespace {
constexpr std::int64_t Hour = 3600LL * 1000;

Prices prices() {
    // API price relative to haiku. Fast mode costs six times as much per token.
    Prices p;
    p.fallback = 3.0;
    for (const auto &[family, price] : {std::pair<const char *, double>{"opus", 5.0},
                                        {"fable", 5.0},
                                        {"sonnet", 3.0},
                                        {"haiku", 1.0},
                                        {"other", 3.0}}) {
        p.byFamily.insert_or_assign(family, price);
        p.byFamily.insert_or_assign(std::string(family) + "-fast", price * 6.0);
    }
    return p;
}
}

ClaudeProvider::ClaudeProvider()
    : m_info(describe()), m_scanner(toStd(ClaudePaths::projects()), Readings::fromLimitMessage) {}

ProviderInfo ClaudeProvider::describe() {
    ProviderInfo claude;
    claude.id = "claude";
    claude.name = "Claude Code";
    claude.planName = "Claude plan";
    claude.prices = prices();

    WindowSpec weekly;
    weekly.id = "weekly";
    weekly.label = "weekly";
    weekly.shortLabel = "wk";
    weekly.limitName = "weekly";
    weekly.budgetName = "Weekly limit";
    weekly.hint = "the 7-day limit, which the plan always has";
    weekly.length = 7LL * 24 * Hour;
    weekly.primary = true;

    // Anthropic dropped the 5-hour window for older accounts, whose usage
    // endpoint reports none (or 0%).
    WindowSpec session;
    session.id = "session";
    session.label = "session";
    session.shortLabel = "5h";
    session.limitName = "5-hour session";
    session.budgetName = "5-hour session limit";
    session.hint = "the 5-hour limit, which starts with the first message";
    session.length = 5LL * Hour;
    session.reset = WindowSpec::Reset::OnUse;
    session.show = WindowSpec::Show::WhenUsed;

    // Fable has its own weekly allowance on top of the plan's, and only
    // Fable responses use it.
    WindowSpec fable;
    fable.id = "fable";
    fable.label = "fable";
    fable.shortLabel = "fable";
    fable.title = "Fable";
    fable.limitName = "Fable weekly";
    fable.budgetName = "Fable weekly allowance";
    fable.hint = "Fable's own 7-day allowance, which only Fable responses use and which drains fast; when it is near, "
                 "prefer another model for subagents and routine steps";
    fable.length = 7LL * 24 * Hour;
    fable.show = WindowSpec::Show::WhenRead;
    fable.modelFilter = "fable";

    claude.windows = {weekly, session, fable};
    return claude;
}
