# allot, for agents

allot measures each project's share of an AI coding agent's plan (Claude
Code's and Antigravity's) and holds projects to budgets. It's a C++17 / Qt 6
Quick app built the way Omarchy's own apps are (qmake6 + make, one binary),
plus a CLI, an MCP server, budget hooks (and a Claude Code status line), a
daemon, and an Omarchy bar widget. Read
[CONTRIBUTING.md](CONTRIBUTING.md) first: its rules apply to agents too.

## Agents run only mise tasks

Anything that builds, tests, lints, or runs allot or its tools (compilers,
qmake/make, clang-*, qmllint, the allot binary, before/after comparisons) goes
through a mise task: `build`, `test`, `test:sanitize`, `lint`, `ci`, `sandbox`,
`sandbox:window`, `sandbox:demo`, `sandbox:bar`, `hooks:install`, `test-hooks`. Git for the branch workflow, `gh` for reading issues and
PRs, and read-only inspection (reading and searching files) are fine.

To try something by hand, use `mise run sandbox -- <allot args>` (`--name N`
keeps the data between runs, `--seed DIR` copies fixtures in, `--bin PATH`
runs another build, e.g. a baseline, in the same sandbox);
`mise run sandbox:window -- --shot FILE` shows the window (`ALLOT_SCREENSHOT_WEEK=N` in
front of it steps back N weeks first);
`mise run sandbox:bar -- --shot FILE [--focus N] [--used PERCENT]` renders the bar panel's donut (Model.js painting on made-up data; Panel.qml itself needs Omarchy's shell);
`mise run sandbox:demo -- --shot FILE` does the same on made-up, calibrated,
connected data (how the README screenshot is made). They run inside
`tests/sandbox.bash`, which refuses to start if anything points at your real
data. Never run `mise run run`: it opens the window on the user's real data.

## Layout

- `src/`: everything in the binary, as a hexagon (ports and adapters). The
  dependency rule points inward: `domain` and `app` (the core) are
  C++17 and the standard library only, with no Qt (`mise run lint:std-core`),
  `app` imports `domain`, and the adapters import both. The core builds as the
  `allot-core` static library (`core/core.pro`, `-fno-exceptions -fno-rtti`);
  the edge sources the app and the tests share are listed in `edges.pri`, and
  the binary is `build/app/allot`. `mise run lint:layers` enforces the layers.
  Functions in all of `src/` stay within the C4 limits (60 lines, 5
  parameters, nesting 4, cognitive complexity 25; `src/.clang-tidy`).
  - `domain/`: value types (usage, readings, budgets, the report, the fit),
    the pure rules on them, and the ports: abstract classes. Storage and
    system ports are `UsageReader`, `UsageWriter`, `FitCache`,
    `NotificationLog`, `ScanLedger`, `BudgetStore`, `Notifier`, `Clock`,
    `WorkspaceProbe`. A provider (an AI coding agent) is declared by
    `ProviderInfo` (id, name, plan name, `WindowSpec`s, prices) and reached
    through `Provider`, which bundles one port per concern: `UsageSource`
    (new usage since a cursor), `PlanSource` (the plan's readings),
    `Integration` (install/remove its hook, status line and MCP config, with
    a neutral `SetupStatus` of parts), `AccountSource` and `ProjectResolver`.
    Their names say nothing about Claude.
  - `app/`: the services that coordinate ports (`ReportService`,
    `ReadingService`, `SyncService`, `SessionService`, `BudgetService`,
    `BudgetHistory`, `NotificationService`, `ProjectNames`, `Attribution`,
    `Calibration`). The logic that isn't a pure rule lives here. Services
    take a `Provider` and loop over its windows; none names one.
  - `infra/`: adapters: `sqlite/` (the store; rows carry a provider column,
    schema migrations by `user_version`), `config/` (budgets.json),
    `notify/` (notify-send), `system/` (the clock), `workspace/` (git
    worktree layout), `omarchy/` (theme, language), and one folder per
    provider: `claude/` (its windows and prices, transcripts, accounts, plan
    record, hook input, `claude` CLI setup) and `agy/` (Antigravity's `agy`:
    its transcripts and project links, `agy usage --json` through a cache that
    only the daemon refreshes, one account; `allot agy setup` adds its
    `PreInvocation` hook, MCP server and skill to agy's own config, with no
    status line; see docs/antigravity.md). `agy` is offered only once
    `ALLOT_AGY_DIR` (default `~/.gemini`) has its folder or `ALLOT_AGY_BIN` (default `agy` on
    PATH) can run; the sandbox sets both so it never is.
    `plain/` has the helpers (JSON, ISO times, paths) of the adapters that must
    build without Qt: both transcript scanners and the model names they use.
    Anything of those that needs Qt is passed in by the provider
    (`Scanner::LimitReader`, `AgyWorkspaces`).
  - `push/` and `runtime.push.*`: `allot-push`, a second program for agents in
    containers (docs/allot-push.md): `RelayService` sends what the scanners find
    through `infra/curl`. `push/push.pro` builds it with no Qt include path.
  - `headless/` and `runtime.headless.*`: the headless `allot`
    (docs/headless.md), the fleet commands for machines without a desktop,
    reading a hub through `infra/curl` (`headless/headless.pro`, no Qt). Its
    `allot skills` prints `skills/*.md`, embedded by `mise run embed-skills`. The
    release workflow ships it and allot-push statically linked
    (`mise run build-portable`).
  - `cli/`, `mcp/`, `ui/`: driving adapters (commands and the daemon, the MCP
    server, the QML window and its `Backend`). They parse and format; the
    decisions are the services'.
  - `runtime.h`: the composition root, one per thread, that builds the
    adapters and services. `Runtime(providerId)` builds them around one
    provider (Claude by default); the daemon makes one per provider, and the
    CLI commands that act on one provider (and `mcp`) take `--provider ID`.
    `main.cpp` sends CLI commands to `cli/` and everything else to the window.
    The window's `Backend` switches provider (P) by rebuilding its runtime;
    `allot providers` and `allot open --provider ID` serve the bar.
  - Includes are relative to `src/` (`#include "domain/usage.h"`).
  - New behavior goes in a service against ports; give each new port a fake
    in `tests/fakes.h` and test the service on it. `FakeProvider` declares
    two windows of its own (`fake.week`, `fake.day`): test services against
    it, never against Claude's windows.
  - Windows and budgets: a window id is the key in budgets.json, readings and
    the report's JSON. A budget is a map of window id to percent. Claude's ids
    are the plain `weekly`, `session`, `fable` (so old files and JSON keep
    working); any other provider prefixes its ids (`codex.weekly`).
  - Adding a provider: write `src/infra/<name>/` implementing `Provider` (its
    `describe()` declares the windows), build it in `Runtime`, and add it to
    `edges.pri`. Domain, services and UI don't change. `mise run lint:layers`
    fails if anything but `runtime.*` includes `infra/claude/` or `infra/agy/`,
    or if "claude" or "fable" appears (any case, comments too) outside
    `src/infra/claude`, `src/infra/agy` (whose third-party quota group is the
    Claude and GPT models), `runtime.*`, `src/i18n` and the SQLite migration,
    or "agy", "antigravity" or "gemini" (whole words) outside `src/infra/agy`,
    `runtime.*` and `src/i18n`. A plan that must be asked for (a command) goes
    behind `PlanSource::refresh()`, which only the daemon calls.
- `omarchy-plugin/`: the bar widget (Omarchy shell plugin). `Model.js` is
  shared with the window: the segments and colors and the donut's geometry, hit testing and painting for the bar (the window's `src/ui/DonutChart.qml` shares the geometry and hit testing).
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
  `ALLOT_FORMAT_FIX=1 mise run lint:format` rewrites files to the format
  instead of reporting.
- You may push branches other than `master`. Opening pull requests, merging,
  and starting workflow runs need the user's specific ask; never push
  `master`. Merging to `master` cuts a public release.
- Run `mise run hooks:install` in a fresh clone. The git hooks (`.githooks/`)
  refuse a non-conventional commit, a commit that touches a rule or a gate
  (deviations, rule tables, `.clang-tidy`, lint and test gates,
  `.coderabbit.yaml`, the hooks) without a `Standards-Approved: maintainer,
  <YYYY-MM-DD>: <the change approved>` trailer (your words, never a quote of
  the user), and a one-sided chart change (window or bar
  alone) without `Surfaces: <reason>`; `pre-push` runs `lint` and `test`. Never
  write a `Standards-Approved` trailer the user hasn't earned: rule changes
  need their explicit approval, and CI re-checks every commit. Never skip a
  hook (`--no-verify`) or edit one to get past it.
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
