#include "runtime.push.h"

#include "infra/agy/scanner.h"
#include "infra/claude/scanner.h"

#include <memory>
#include <string>
#include <vector>

std::vector<PushSource> pushSources(const Environment &env) {
    std::vector<PushSource> sources;
    if (const std::string claude = env("CLAUDE_CONFIG_DIR"); !claude.empty())
        sources.push_back({"claude", claude, std::make_unique<Scanner>(claude + "/projects")});
    if (const std::string gemini = env("ADJUTANT_GEMINI_DIR"); !gemini.empty())
        sources.push_back({"agy", gemini, std::make_unique<AgyScanner>(gemini + "/antigravity-cli/brain")});
    return sources;
}
