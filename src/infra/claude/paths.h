#pragma once

#include <QString>

// Where Claude Code and Omarchy's Claude records live, each overridable from
// the environment so the test suites can point the binary at a temp directory
// instead of the user's real data.
namespace ClaudePaths {
// Claude Code's config directory: ALLOT_CLAUDE_DIR, CLAUDE_CONFIG_DIR, ~/.claude.
QString dir();
// Where transcripts live: <dir>/projects.
QString projects();
// The home every Claude session starts in, which holds the login of the
// account seated there: ALLOT_CLAUDE_DIR, else ~/.claude. Unlike dir(), it
// ignores CLAUDE_CONFIG_DIR, which a session pins to its own account's home.
QString seatedHome();
// The user-scope state file of the login in the shared home: ~/.claude.json,
// or inside ALLOT_CLAUDE_DIR. Unlike state(), it ignores CLAUDE_CONFIG_DIR.
QString seatedState();
// Where the primary account's login waits while another account is seated,
// beside the registry, as Omarchy's switcher keeps it.
QString parkedPrimaryHome();
// Claude Code's settings file, where the hook and status line are registered.
QString settings();
// Claude Code's user-scope state file, where `claude mcp add -s user` writes.
QString state();
// The Claude record Omarchy's Agents panel collects every few minutes.
QString omarchyUsage();
// Omarchy's Claude account registry (the account switcher's state).
QString omarchyAccounts();
}
