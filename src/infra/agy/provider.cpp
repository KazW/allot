#include "infra/agy/provider.h"

#include "infra/agy/paths.h"

#include <cstdint>

namespace {
constexpr std::int64_t Hour = 3600LL * 1000;
constexpr std::int64_t Week = 7LL * 24 * Hour;

WindowSpec window(const char *id, const char *label, const char *shortLabel, const char *budgetName,
                  std::int64_t length, WindowSpec::Show show, const char *filter) {
    WindowSpec w;
    w.id = id;
    w.label = label;
    w.shortLabel = shortLabel;
    w.limitName = label;
    w.budgetName = budgetName;
    w.length = length;
    // A window exists only after a response and then runs for its length.
    w.reset = WindowSpec::Reset::OnUse;
    w.show = show;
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
      m_scanner(AgyPaths::brain(), AgyPaths::summaries()) {}

ProviderInfo AgyProvider::describe() {
    ProviderInfo agy;
    agy.id = "agy";
    agy.name = "Antigravity";
    agy.planName = "Antigravity plan";
    agy.prices = prices();

    WindowSpec geminiWeekly = window("agy.gemini.weekly", "gemini weekly", "g-wk", "Gemini weekly limit", Week,
                                     WindowSpec::Show::Always, "gemini");
    geminiWeekly.hint = "the 7-day limit of the Gemini models, which starts with the first response";
    geminiWeekly.primary = true;
    WindowSpec gemini5h = window("agy.gemini.5h", "gemini 5-hour", "g-5h", "Gemini 5-hour limit", 5LL * Hour,
                                 WindowSpec::Show::WhenUsed, "gemini");
    gemini5h.hint = "the 5-hour limit of the Gemini models";
    WindowSpec otherWeekly = window("agy.other.weekly", "claude/gpt weekly", "3p-wk", "Claude/GPT weekly limit", Week,
                                    WindowSpec::Show::WhenUsed, "3p");
    otherWeekly.hint = "the 7-day limit of the third-party (Claude and GPT) models";
    WindowSpec other5h = window("agy.other.5h", "claude/gpt 5-hour", "3p-5h", "Claude/GPT 5-hour limit", 5LL * Hour,
                                WindowSpec::Show::WhenUsed, "3p");
    other5h.hint = "the 5-hour limit of the third-party (Claude and GPT) models";
    agy.windows = {geminiWeekly, gemini5h, otherWeekly, other5h};
    return agy;
}
