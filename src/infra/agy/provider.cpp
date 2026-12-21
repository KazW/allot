#include "infra/agy/provider.h"

#include "infra/agy/paths.h"
#include "infra/agy/summaries.h"
#include "qtstd.h"

#include <cstdint>

namespace {
constexpr std::int64_t Hour = 3600LL * 1000;
constexpr std::int64_t Week = 7LL * 24 * Hour;

// A window exists only after a response and then runs for its length.
WindowSpec onUse(std::int64_t length, const char *filter) {
    WindowSpec w;
    w.length = length;
    w.reset = WindowSpec::Reset::OnUse;
    w.show = WindowSpec::Show::WhenUsed;
    w.modelFilter = filter;
    return w;
}

Prices prices() {
    // The quota is proportional to the cost of the tokens. The third-party
    // figures are Anthropic's own ratios (the GPT one is a placeholder);
    // Gemini's codenames have no public price, so each is 1 until the
    // calibration separates them.
    Prices p;
    p.fallback = 1;
    p.byFamily = {{"3p-opus", 5.0},      {"3p-sonnet", 3.0},          {"3p-gpt", 3.0},
                  {"gemini-neon", 1.0},  {"gemini-carbon", 1.0},      {"gemini-hydrogen", 1.0},
                  {"gemini-argon", 1.0}, {"gemini-orchestrator", 1.0}};
    return p;
}
}

AgyProvider::AgyProvider()
    : m_info(describe()), m_plan(AgyPaths::usageCache(), AgyPaths::brain()),
      m_scanner(toStd(AgyPaths::brain()), AgySummaries::opener(AgyPaths::summaries())) {}

ProviderInfo AgyProvider::describe() {
    ProviderInfo agy;
    agy.id = "agy";
    agy.name = "Antigravity";
    agy.planName = "Antigravity plan";
    agy.prices = prices();

    WindowSpec geminiWeekly = onUse(Week, "gemini");
    geminiWeekly.id = "agy.gemini.weekly";
    geminiWeekly.label = geminiWeekly.limitName = "gemini weekly";
    geminiWeekly.shortLabel = "Gemini weekly";
    geminiWeekly.budgetName = "Gemini weekly limit";
    geminiWeekly.hint = "the 7-day limit of the Gemini models, which starts with the first response";
    geminiWeekly.show = WindowSpec::Show::Always;
    geminiWeekly.primary = true;

    WindowSpec gemini5h = onUse(5LL * Hour, "gemini");
    gemini5h.id = "agy.gemini.5h";
    gemini5h.label = gemini5h.limitName = "gemini 5-hour";
    gemini5h.shortLabel = "Gemini 5h";
    gemini5h.budgetName = "Gemini 5-hour limit";
    gemini5h.hint = "the 5-hour limit of the Gemini models";

    WindowSpec otherWeekly = onUse(Week, "3p");
    otherWeekly.id = "agy.other.weekly";
    otherWeekly.label = otherWeekly.limitName = "claude/gpt weekly";
    otherWeekly.shortLabel = "Claude/GPT weekly";
    otherWeekly.budgetName = "Claude/GPT weekly limit";
    otherWeekly.hint = "the 7-day limit of the third-party (Claude and GPT) models";

    WindowSpec other5h = onUse(5LL * Hour, "3p");
    other5h.id = "agy.other.5h";
    other5h.label = other5h.limitName = "claude/gpt 5-hour";
    other5h.shortLabel = "Claude/GPT 5h";
    other5h.budgetName = "Claude/GPT 5-hour limit";
    other5h.hint = "the 5-hour limit of the third-party (Claude and GPT) models";
    agy.windows = {geminiWeekly, gemini5h, otherWeekly, other5h};
    return agy;
}
