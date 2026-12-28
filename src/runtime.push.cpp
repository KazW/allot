#include "runtime.push.h"

#include "infra/agy/scanner.h"
#include "infra/chatgpt/scanner.h"
#include "infra/plain/files.h"
#include "infra/claude/scanner.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

std::vector<PushSource> pushSources(const Environment &env) {
    std::vector<PushSource> sources;
    // Only for the transcripts: Adjutant's own ledger says it line by line.
    const UsageAttribution run = singleRun(env);
    if (const std::string claude = env("CLAUDE_CONFIG_DIR"); !claude.empty())
        sources.push_back({"claude", claude, std::make_unique<Scanner>(claude + "/projects"), std::nullopt, run});
    if (const std::string gemini = env("ADJUTANT_GEMINI_DIR"); !gemini.empty())
        sources.push_back(
            {"agy", gemini, std::make_unique<AgyScanner>(gemini + "/antigravity-cli/brain"), std::nullopt, run});
    if (const auto state = env("ADJUTANT_STATE_DIR");
        !state.empty()
        && (sources.empty() || Plain::isDirectory(state + "/usage") || Plain::isDirectory(state + "/limits"))) {
        auto scanner = std::make_unique<ChatGPTScanner>(state, env("ALLOT_PROJECT"), env("ADJUTANT_WORKSPACE"),
                                                        env("ALLOT_ACCOUNT"), ChatGPTScanner::Reads::UsageAndLimits);
        const std::string project = scanner->project();
        sources.push_back({ChatGPTScanner::ProviderId, state, std::move(scanner), project});
    }
    return sources;
}
