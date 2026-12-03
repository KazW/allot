#pragma once

#include <QString>

// Where Antigravity's `agy` keeps its records, and allot's own cache of its
// plan, each overridable from the environment so the test suites can point
// the binary at a temp directory instead of the user's real data.
namespace AgyPaths {
// agy's config root: ALLOT_AGY_DIR, ~/.gemini.
QString dir();
// <dir>/config: the hooks and MCP servers agy reads at startup.
QString config();
// <dir>/config/hooks.json and <dir>/config/mcp_config.json.
QString hooks();
QString mcpConfig();
// ~/.agents/skills/allot-budget: the folder agy discovers allot's skill in
// (the cross-tool skills folder, not under <dir>).
QString skillFolder();
// <dir>/antigravity-cli, where the CLI keeps what it records.
QString cli();
// One folder per conversation, each with its transcript.
QString brain();
// The live database that names each conversation's workspace.
QString summaries();
// The `agy` executable: ALLOT_AGY_BIN, else the first on PATH; empty when
// there is none that can run.
QString binary();
// allot's copy of the last `agy usage` it fetched.
QString usageCache();
// Whether agy looks installed here: it has left its folder, or it can be run.
bool installed();
}
