# allot, for agents

allot measures each Claude Code project's share of the Claude plan and holds
projects to budgets. It's a C++17 / Qt 6 Quick app built the way Omarchy's own
apps are (qmake6 + make, one binary), plus a CLI, an MCP server, a Claude Code
hook and status line, a daemon, and an Omarchy bar widget. Read
[CONTRIBUTING.md](CONTRIBUTING.md) first: its rules apply to agents too.

## Layout

- `src/`: everything in the binary. `main.cpp` sends CLI commands to `cli.cpp`
  and everything else to the QML window (`Main.qml`, `PieChart.qml`, ...).
  The logic lives in `scanner`, `report`, `calibration`, `readings`,
  `accounts`, `budgets`, and `store` (SQLite).
- `omarchy-plugin/`: the bar widget (Omarchy shell plugin). `Model.js` is
  shared with the window: the pie's segments, colors, and painting.
- `tests/`: Qt tests, CLI shell tests (`tests/cli/*.sh`), the bar model test.
- `pkgbuild/`: the local Arch package (`mise run install`). `aur/`: the AUR
  package that the release workflow publishes.
- `.mise/tasks/`: every task, as a bash script with a `#MISE description=`
  header. Add tasks there, never inline in `mise.toml`.

## How to work here

- Work in a git worktree on a branch, never in `master`: the repo is a bare
  clone at `../.repo` with worktrees beside it (`../master`,
  `../feat-project-names`). Remove the worktree once its branch is merged.
- Run `mise run ci` before calling anything done. It includes the linters
  (`mise run lint`: warnings as errors, clang-tidy, clang-format, qmllint,
  actionlint); fix what they report instead of switching a check off.
- Don't push, open pull requests, or start workflow runs unless the user asks
  for that specifically. Merging to `master` cuts a public release.
- Commit with Conventional Commits: the type decides the next version (see
  CONTRIBUTING.md). Don't hand-edit version numbers; the version comes from
  the release tag.
- Install only through the package manager (`mise run install`, or the AUR
  package), never by copying the binary somewhere.
- After installing a new bar widget, the Omarchy shell must restart to load
  it (`allot bar install` does that).
- Keep the user's data private: no real project names, paths, emails, or
  account details in issues, commits, screenshots, or test fixtures.

## Testing against real data

The CLI reads the user's real data by default. To test without touching it,
point allot elsewhere: `ALLOT_CLAUDE_DIR`, `ALLOT_STATE_DIR`,
`ALLOT_CONFIG_DIR`, `ALLOT_OMARCHY_USAGE`, `ALLOT_ACCOUNTS` (the CLI tests'
`tests/cli/lib.bash` sets them all to a sandbox).
