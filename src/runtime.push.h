#pragma once

#include "domain/usage_source.h"
#include "push/config.h"

#include <memory>
#include <string>
#include <vector>

// The composition root of allot-push: which providers it reads, and where.
struct PushSource {
    std::string provider;
    std::string folder;  // the agent's own, which must be there
    std::unique_ptr<UsageSource> usage;
};

// The providers whose records the environment names a folder for:
//   CLAUDE_CONFIG_DIR    Claude Code's
//   ADJUTANT_GEMINI_DIR  Antigravity's
// Only those named: the one account it is told is that agent's.
[[nodiscard]] std::vector<PushSource> pushSources(const Environment &env);

// What to tell the user when the environment names none.
inline constexpr const char *NoPushSources = "set CLAUDE_CONFIG_DIR or ADJUTANT_GEMINI_DIR to the agent's folder";
