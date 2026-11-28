# allot, for agents

allot measures each Claude Code project's share of the Claude plan and holds
projects to budgets. It's a C++17 / Qt 6 Quick app built the way Omarchy's own
apps are (qmake6 + make, one binary), plus a CLI, an MCP server, a Claude Code
hook and status line, a daemon, and an Omarchy bar widget. Read
[CONTRIBUTING.md](CONTRIBUTING.md) first: its rules apply to agents too.

## Agents run only mise tasks

Anything that builds, tests, lints, or runs allot or its tools (compilers,
qmake/make, clang-*, qmllint, the allot binary, before/after comparisons) goes
through a mise task: `build`, `test`, `lint`, `ci`, `sandbox`,
`sandbox:window`. Git for the branch workflow, `gh` for reading issues and
PRs, and read-only inspection (reading and searching files) are fine.

To try something by hand, use `mise run sandbox -- <allot args>` (`--name N`
keeps the data between runs, `--seed DIR` copies fixtures in, `--bin PATH`
runs another build, e.g. a baseline, in the same sandbox);
`mise run sandbox:window -- --shot FILE` shows the window. They run inside
`tests/sandbox.bash`, which refuses to start if anything points at your real
data. Never run `mise run run`: it opens the window on the user's real data.

## Layout

- `src/`: everything in the binary, as a hexagon (ports and adapters). The
  dependency rule points inward: `domain` imports nothing but Qt's value
  types, `app` imports `domain`, and the adapters import both.
  `mise run lint:layers` enforces it.
  - `domain/`: value types (usage, readings, budgets, the report, the fit),
    the pure rules on them, and the ports: abstract classes (`UsageReader`,
    `UsageWriter`, `FitCache`, `NotificationLog`, `ScanLedger`, `BudgetStore`,
    `Notifier`, `Clock`, `ReadingSource`, `UsageScanner`, `AccountSource`,
    `ProjectResolver`, `WorkspaceProbe`, `AgentSetup`). Their names say
    nothing about Claude.
  - `app/`: the services that coordinate ports (`ReportService`,
    `ReadingService`, `SyncService`, `SessionService`, `BudgetService`,
    `NotificationService`, `ProjectNames`, `Attribution`, `Calibration`).
    The logic that isn't a pure rule lives here.
  - `infra/`: adapters: `sqlite/` (the store), `config/` (budgets.json),
    `notify/` (notify-send), `system/` (the clock), `workspace/` (git
    worktree layout), `omarchy/` (its usage poller, theme, language), and
    `claude/` (transcripts, accounts, hook input, `claude` CLI setup).
  - `cli/`, `mcp/`, `ui/`: driving adapters (commands and the daemon, the MCP
    server, the QML window and its `Backend`). They parse and format; the
    decisions are the services'.
  - `runtime.h`: the composition root, one per thread, that builds the
    adapters and services. `main.cpp` sends CLI commands to `cli/` and
    everything else to the window.
  - Includes are relative to `src/` (`#include "domain/usage.h"`).
  - New behavior goes in a service against ports; give each new port a fake
    in `tests/fakes.h` and test the service on it.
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
  actionlint, the layer check); fix what they report instead of switching a check off.
- You may push branches other than `master`. Opening pull requests, merging,
  and starting workflow runs need the user's specific ask; never push
  `master`. Merging to `master` cuts a public release.
- Commit with Conventional Commits: the type decides the next version (see
  CONTRIBUTING.md). Don't hand-edit version numbers; the version comes from
  the release tag.
- Install only through the package manager (`mise run install`, or the AUR
  package), never by copying the binary somewhere.
- After installing a new bar widget, the Omarchy shell must restart to load
  it (`allot bar install` does that).
- Keep the user's data private: no real project names, paths, emails, or
  account details in issues, commits, screenshots, or test fixtures.

## Testing without real data

`tests/sandbox.bash` is the one sandbox definition (HOME, the XDG directories,
the `ALLOT_*` paths, stubbed `notify-send`/`hyprctl`/Omarchy commands); the
CLI tests (`tests/cli/lib.bash`) and the sandbox tasks both use it.
