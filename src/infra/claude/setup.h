#pragma once

#include "domain/agent_setup.h"

// Connects allot to Claude Code: the MCP server at user scope, the
// UserPromptSubmit hook that enforces budgets, and the status line that
// records the plan's readings.
class ClaudeSetup : public AgentSetup {
  public:
    [[nodiscard]] SetupStatus status() const override;
    // An existing status line that isn't allot's is only replaced when asked.
    SetupResult connect(const SetupRequest &request) override;
    SetupResult disconnect() override;
    // The claude CLI, from PATH or ALLOT_CLAUDE_BIN (tests point it at a fake).
    static QString claudeBinary();
};
