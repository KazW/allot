#pragma once

#include "domain/usage_source.h"
#include "push/config.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

// The composition root of allot-push: which providers it reads, and where.
struct PushSource {
    std::string provider;
    std::string folder;  // the agent's own, which must be there
    std::unique_ptr<UsageSource> usage;
    // An explicit key for a source that must not use the current folder.
    std::optional<std::string> project = std::nullopt;
    // The one agent or run its records are of (see singleRun), for a source
    // whose records don't say; empty when that isn't certain.
    UsageAttribution attribution = {};
};

// The providers whose records the environment names a folder for:
//   CLAUDE_CONFIG_DIR    Claude Code's
//   ADJUTANT_GEMINI_DIR  Antigravity's
//   ADJUTANT_STATE_DIR  Adjutant native records
[[nodiscard]] std::vector<PushSource> pushSources(const Environment &env);

// What to tell the user when the environment names none.
inline constexpr const char *NoPushSources =
    "set ADJUTANT_STATE_DIR, CLAUDE_CONFIG_DIR or ADJUTANT_GEMINI_DIR to the agent's folder";
