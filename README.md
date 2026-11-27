# allot

Each project's share of your Claude plan, and a budget for it that Claude
Code respects.

![allot](docs/screenshot.png)

Claude's plan has two limits, a 5-hour session and a 7-day week, and
Anthropic reports how much of each you've used, but not *which project* used
it. allot works that out per project folder from Claude Code's transcripts,
lets you give each project a budget (a share of either limit), and stops new
prompts in a project once it's spent.

## How it measures

- **Tokens are exact.** Every API response is in the transcripts
  (`~/.claude/projects`) with its input, output, cache-write (5 m and 1 h) and
  cache-read counts. Claude Code writes a response several times while it
  streams, and agentic turns report their calls in `iterations[]`; allot
  counts each response once. Subagent transcripts roll up into the project
  that started them, and `.claude/worktrees/*` sessions into their project.
- **Percentages are calibrated estimates.** Anthropic doesn't publish how
  tokens turn into plan usage. allot's status line receives the plan's
  official percentages (0.1% resolution) from the rate-limit headers of every
  response, at no extra request; Omarchy's Agents panel adds readings while no
  session is open. Each time the official percentage steps up, allot sums the
  tokens each model family used in that interval and fits — non-negative
  least squares over the last two weeks — how many points one cost unit of
  each family is worth. Steps that rose far more than local usage explains
  were claude.ai or another machine; they're dropped from the fit and shown
  as **elsewhere**.
- Until there are six steps, the official percentage is split between
  projects by API price ratios, and the window says it's calibrating.

## Budgets

A budget is a percentage of the plan's weekly limit, its 5-hour limit, or
both. At 80% the daemon notifies you and the hook tells Claude to work
frugally; at 100% the hook blocks new prompts in that project, saying how to
raise the budget. If allot itself fails, the hook lets the prompt through.

## Agents

`allot claude setup` registers, for every Claude Code session:

- the **MCP server** at user scope, with `budget_status` and `usage_report`
  tools, and the **budget skill** delivered over MCP (`allot:budget`, through
  the `io.modelcontextprotocol/skills` extension), so nothing is installed per
  project;
- the **UserPromptSubmit hook** that enforces budgets;
- the **status line**, which records the plan's readings and shows the
  project's share (`allot storefront ~6.2%/8% wk ~18.0%/30% 5h · plan 19.8% wk`).

It keeps a one-time backup of `settings.json` as `settings.json.allot-backup`,
and won't replace a status line you already have unless asked
(`--replace-statusline`). `allot claude remove` undoes all of it.

Every command takes `--json`, exits 0 or 1, and writes errors to stderr:

```sh
allot status                     # this directory's project
allot status --all --json        # every project
allot budget set ~/Work/app --weekly 25 --session 40
allot budget clear ~/Work/app
allot calibration                # what one million output tokens costs, per model
allot claude setup | remove | status
```

## Keys

| Key | Action |
| --- | --- |
| ↑ ↓ / J K | Select a project |
| Space / Enter | Set the selected project's budget |
| Delete | Remove its budget |
| Ctrl+Z / Ctrl+Shift+Z | Undo / redo a budget change |
| R | Refresh now |
| C | Connect Claude Code |
| ? | Show every shortcut |
| Q | Quit |

## Build

Qt 6 and GCC come from Omarchy's packages (the installed binary links the
system Qt); mise pins the tools the tasks use.

```sh
mise run doctor     # check the system build dependencies
mise run build      # build/allot
mise run test       # Qt Test unit suite, then the shell suite in tests/cli
mise run lint       # shellcheck
mise run install    # makepkg -fsi: the binary, launcher entry, icon, and user service
systemctl --user enable --now allot
allot claude setup
```

## Files

| Path | What |
| --- | --- |
| `~/.config/allot/budgets.json` | Budgets, by project path |
| `~/.local/state/allot/allot.db` | Responses, plan readings, calibration (SQLite) |
