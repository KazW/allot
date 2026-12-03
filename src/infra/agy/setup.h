#pragma once

#include "domain/integration.h"

// Connects allot to agy by adding entries to its config, and nothing more:
// allot's own key in config/hooks.json (a PreInvocation hook that enforces
// budgets), its own server in config/mcp_config.json, and the budget skill in
// ~/.agents/skills/allot-budget. Other entries in those files are never
// touched, and remove takes out only what setup added. There is no status
// line (see docs/antigravity.md).
class AgySetup : public Integration {
  public:
    [[nodiscard]] SetupStatus status() const override;
    SetupResult connect(const SetupRequest &request) override;
    SetupResult disconnect() override;
    // The hook payload (camelCase JSON): the session is the root
    // conversation (else the conversation), the transcript is transcriptPath
    // when it names a file, and the directories are cwd, then each workspace
    // path. Readings are empty: the hook input carries none.
    [[nodiscard]] SessionEvent sessionEvent(const std::string &payload) const override;
    // PreInvocation's output, see AgyHook: only the first call of a turn can
    // block, a call after it warns once.
    [[nodiscard]] std::string hookReply(const std::string &payload, const HookVerdict &verdict) override;
};
