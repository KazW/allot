#pragma once

#include <QString>

// Every location allot reads or writes, each overridable from the
// environment so the test suites can point the binary at a temp directory
// instead of the user's real Claude Code data.
namespace Paths {
// Claude Code's config directory: ALLOT_CLAUDE_DIR, CLAUDE_CONFIG_DIR, ~/.claude.
QString claudeDir();
// Where transcripts live: <claudeDir>/projects.
QString claudeProjects();
// Claude Code's settings file, where the hook and status line are registered.
QString claudeSettings();
// Claude Code's user-scope state file, where `claude mcp add -s user` writes.
QString claudeState();
// allot's own state: ALLOT_STATE_DIR or $XDG_STATE_HOME/allot.
QString stateDir();
QString database();
// allot's config: ALLOT_CONFIG_DIR or $XDG_CONFIG_HOME/allot.
QString configDir();
QString budgets();
// The Claude record Omarchy's Agents panel collects every few minutes.
QString omarchyUsage();
// Omarchy's Claude account registry (the account switcher's state).
QString omarchyAccounts();
}
