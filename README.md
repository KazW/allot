# allot

Each project's share of your AI coding plan (Claude Code, and Antigravity's
`agy`), and a budget for it that the agent respects.

![allot](docs/screenshot.png)

The numbers below are Claude's; Antigravity is covered under
[More than one provider](#more-than-one-provider). Claude's plan has a weekly limit, a separate weekly allowance for Fable, and
on some plans a 5-hour limit. Anthropic reports how much of each you've used,
but not *which project* used it. allot works that out per project folder from
Claude Code's transcripts, shows the plan as a donut with a segment per project,
lets you give each project a budget (a share of any of those limits), and
stops new prompts in a project once it's spent.

## How it measures

This is how Claude is measured. Antigravity's `agy` is read the same way
from its own transcripts (token counts exact, percentages calibrated per
window), but its plan readings come from `agy usage --json`, which only the
daemon polls, instead of a status line.

- **Tokens are exact.** Every API response is in the transcripts
  (`~/.claude/projects`) with its input, output, cache-write (5 m and 1 h) and
  cache-read counts. Claude Code writes a response several times while it
  streams, and agentic turns report their calls in `iterations[]`; allot
  counts each response once. Subagent transcripts roll up into the project
  that started them, and `.claude/worktrees/*` sessions into their project.
- **Percentages are calibrated estimates.** Anthropic doesn't publish how
  tokens turn into plan usage. allot's status line receives the plan's
  official percentages from the rate-limit headers of every
  response (1% resolution), at no extra request; Omarchy's Agents panel adds
  readings while no session is open, and every "you've hit your limit"
  message in a transcript is an exact 100%. Each time the official percentage steps up, allot sums the
  tokens each model family used in that interval and fits — non-negative
  least squares over the current week's steps, each weighted by its cost — how
  many points one cost unit is worth. A reading dated more than two hours before the
  window it names began (when that window has readings of its own), or one
  that other sessions contradict by three points or more a moment later, is
  set aside. Each week is fitted on its own, because Anthropic's
  allotment changes from week to week but holds within one. Steps that rose far more than local usage explains
  were claude.ai or another machine; they're dropped from the fit and shown
  as **elsewhere**.
- Until there are six steps, the official percentage is split between
  projects by API price ratios, and the window says it's calibrating.

## Accounts

(Claude only: Antigravity is read as one account.)

Omarchy's account switcher runs several Claude accounts (say, a personal Max
plan and a work Pro plan) over the same transcripts. allot attributes each
response to the account its session was running as: from each account's
`session-env` folders, from the account the hook and status line run under
(`CLAUDE_CONFIG_DIR`, or `OMARCHY_AGENT_CLAUDE_HOME`, which is empty for the
seated account), and from "you've hit your weekly limit" messages, whose reset
time names the account, after which that account can't answer until it resets.

Since Omarchy 4.6 every session starts in `~/.claude`, which holds the login of
the account that is *seated* (the registry's `seated` key); switching moves
another login in, and running sessions follow on their next message. So a
session in `~/.claude` belongs to whichever account was seated when each
response was made. allot keeps that history itself (each time it runs it
notes the seat, and on its first run it dates the primary account's move out of
`~/.claude` by when Omarchy made the primary's waiting home), and the readings
of the status line are the seated account's. A registry without `seated` is an
older Omarchy, where `~/.claude` is the primary's. Each account has its own readings, calibration, and report
(`--account`, or Tab in the window), and a budget is held against the plan of
the account the session runs on.

Each account's plan is named the way Anthropic names it now (Pro, Max, Ultra;
Max 20x became Ultra on October 30, 2026), read from that account's Claude
Code profile, which Claude Code keeps current through upgrades. On an account
with no 5-hour window (Ultra drops it), allot hides the 5-hour numbers.

## How accurate

Token counts are exact. The percentages are checked with
`allot calibration --check`, which predicts every long rise of the official
percentage (a window from its reset to a "you've hit your limit", or to now)
from the others. On the history this was built against:

- **Fable's allowance**: within about 9 points per week.
- **The weekly limit**: Anthropic changes a plan's allotment from week to
  week (past weeks that hit 100% differ by up to 1.5x on the same usage),
  but not within a week. So allot fits each week on its own: the week so far
  (0% at the reset to the latest reading) fixes the rate, and the 1% steps
  that follow check it held. `--check` predicts each step of a window from
  the window's other steps.

## Budgets

A budget is a percentage of the plan's weekly limit, its 5-hour limit, or
both. At 80% the daemon notifies you and the hook tells Claude to work
frugally; at 100% the hook blocks new prompts in that project, saying how to
raise the budget. If allot itself fails, the hook lets the prompt through.

Budget a project before it has any usage: `allot budget set ~/Work/new-app
--weekly 10` works for a folder allot has not seen yet, and the window's A key
does the same from a folder picker. It shows at 0% until it has usage.

### Default budget

Without one, a project with no budget of its own can use the whole plan. A
**default budget** caps them all: every project without its own budget gets
it, a new folder from its very first prompt, and a project's own budget is
unaffected. It is a percentage per window like any budget, and a window left
unset follows the weekly one.

```sh
allot budget default --weekly 5    # every project without a budget: 5% of the week
allot budget default clear         # off again (the default, until you set it)
```

### Reserve

A **reserve** holds part of the plan back for work that must not run dry,
such as troubleshooting the machine. Once a window's usage reaches 100% minus
the reserve, every project is blocked, except the **reserve users** you
mark (an infrastructure folder, say), which may keep going into the reserve.
Other windows follow the weekly reserve unless set; the reserve is off until
you set it.

```sh
allot reserve set --weekly 10      # hold back the last 10% of the week
allot reserve allow ~/Work/infra   # this folder may use it
allot reserve disallow ~/Work/infra
allot reserve                      # the reserve and its users
allot reserve clear
```

The hook says which rule applied when it blocks: the project's own budget,
the default budget, or the reserve being reached by a project that is not a
reserve user, each with the command that changes it. The status line shows the
reserve (held back, near, reached, or in use by a reserve user),
`budget_status` and `allot status` report the same, and the daemon notifies
when the reserve is about to be reached (within 5 points) and when it is,
once per window like budget alerts. Merged projects count as a reserve user
when the target or any project merged into it is one, the same way a merged
budget is found.

In the window, D opens the default budget and the reserve (with the reserve
users, which E also toggles for the selected project) and A adds a folder
that has no usage yet; the plan row marks where the reserve begins. All of it
undoes with Ctrl+Z.

Everything is kept in allot's database, beside the budgets, names and merges,
and can change while allot runs. `allot budget export` prints it as JSON, in
the shape `budgets.json` had. A `~/.config/allot/budgets.json` (an older
allot's, or one written by hand) is taken in the next time allot reads its
budgets, replacing what was stored, and moved aside to `budgets.json.imported`.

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

### Antigravity

When Antigravity's `agy` is installed, `allot agy setup` adds allot to it
(only entries, never replacing a file; each file is written atomically, and
the first time a file that exists is changed a copy is kept beside it as
`<file>.allot-backup`):

- the **budget hook**, `allot` in `~/.gemini/config/hooks.json`
  (`PreInvocation`). `agy` calls it before every model call, so allot blocks
  only the first call of a turn (when the project is over its budget or the
  reserve is reached) and never stops a turn that is already running: later
  calls get one short warning;
- the **MCP server**, `allot` in `~/.gemini/config/mcp_config.json`
  (`allot mcp --provider agy`);
- the **budget skill**, in `~/.agents/skills/allot-budget`.

Other hooks, servers and settings in those files are left as they are (the
files are rewritten with their keys sorted). `allot agy remove` takes out
exactly what setup added, and `allot agy status` shows each part. There is no
status line.

Every command takes `--json`, exits 0 or 1, and writes errors to stderr:

```sh
allot status                     # this directory's project
allot status --all --json        # every project
allot status --week -1           # last week; --week 2026-11-24 for the week holding that date
allot budget set ~/Work/app --weekly 25 --session 40
allot budget set ~/Work/app --session clear  # a window with no share of its own follows the weekly one
allot budget clear ~/Work/app
allot budget default --weekly 5  # a budget for every project without one; `clear` removes it
allot reserve set --weekly 10    # hold back the last 10%; `allow DIR`, `disallow DIR`, `clear`
allot project rename ~/Work/app storefront   # a display name; --clear brings back the folder's
allot project merge ~/Work/old-app ~/Work/app  # count old-app's usage and budget under app
allot project unmerge ~/Work/old-app
allot project list               # every name and merge
allot calibration [--check]      # the fitted rate; --check tests it against past limit hits
allot accounts                   # the Claude accounts, * marks the one new sessions use
allot claude setup | remove | status
```

## More than one provider

With a second provider installed (Antigravity), P in the window cycles
between them, each with its own donut, windows, accounts and budgets (the
budget editor shows the selected provider's windows, and a project's budgets
for each are kept side by side). The bar shows the provider
closest to its limit, the highest used share of its primary window, lists the
other in its tooltip, and has a tab for each in its panel; clicking through
opens the window on the one shown. `allot providers` lists what is on offer
and `allot open --provider ID` opens the window on one.

## Donut or bars

The window opens on a donut of the plan with a segment per project, and a
legend beside it with each project's share and budget. Point at a segment to
name it, or select it with ↑/↓ to see its models and set its budget with
Space. ←/→ switches between the weekly, 5-hour, and Fable donuts, and V switches
to per-project bars (all three windows side by side). allot remembers the
view you left it on.

## Renaming and merging projects

A project is named after its folder. Press N on a project (or run
`allot project rename`) to give it a name that shows everywhere instead: the
window, the bar, `allot status`, the status line, and the MCP tools. An empty
name brings the folder's back.

Moving or renaming a folder makes Claude Code start a new transcript folder, so
allot sees two projects. Press M to merge the old one into the new one (or run
`allot project merge OLD NEW`): its usage, history and budget then count under
the new one, and the hook and MCP tools treat both folders as one project. If
both had budgets, the target's wins. A merge is only a mapping kept with
the budgets, so U (or `allot project unmerge`) and Ctrl+Z split them back
exactly as they were.

## In the bar

`allot bar install` puts a donut icon on the Omarchy bar next to Agents. Click it
for the whole plan as one donut, with a segment per project in the theme's colors
and what's left of the plan. Point at a segment, or step through them with ↑/↓,
to see the project's name, its share, and its budget. A segment past its budget
gets an urgent edge, and a dot on the icon warns when any project is near or
over its budget.

| Key | In the panel |
| --- | --- |
| ←/→ | Weekly, 5-hour, or Fable window |
| ↑/↓ | Step through the segments |
| A | Next account (or click its tab) |
| P / Shift+P | Next / previous provider (or click its tab), when more than one is available |
| F | This machine or the fleet (or click its tab), when connected to a hub; a stale fleet says so |
| V | Switch between the donut and per-project bars |
| Enter | Open allot |
| R | Refresh |

The panel opens on the account Omarchy's switcher has active. The view it
opens in is the widget's `view` setting (`Donut` or `Bars`; a saved `Pie` still shows the donut) in Omarchy's bar
settings. The package owns the widget (`/usr/share/allot/omarchy-plugin`), and
`allot bar install` links it into `~/.config/omarchy/plugins`. The shell keeps
the widget it loaded, so after upgrading the package, run `allot bar install`
again (it restarts the shell) to load the new one. `allot bar remove` takes
it off.

## Keys

| Key | Action |
| --- | --- |
| ↑ ↓ / J K | Select a project |
| P / Shift+P | Next / previous provider, when more than one is available: each has its own donut, windows and budgets |
| F | This machine or the fleet, when connected to a hub: the fleet is the hub's report, read-only, and its last answer (marked stale) when the hub can't be reached |
| [ ] | A week back / forward: past weeks show usage only |
| Space / Enter | Set the selected project's budget; on "Other projects", fold or unfold the projects inside it |
| Delete | Remove its budget |
| A | Add a project with no usage yet (type its folder, or Ctrl+O to pick it) and budget it |
| D | Default budget, reserve and reserve users |
| E | Let the selected project (also one listed inside "Other projects") use the plan's reserve, or stop it |
| N | Name the selected project (empty: the folder's name) |
| M | Merge it into another project |
| U | Split a merged project back out |
| Ctrl+Z / Ctrl+Shift+Z | Undo / redo a budget, reserve, name, or merge change |
| R | Refresh now |
| C | Connect the selected provider: Claude Code (MCP server, budget hook, status line) or Antigravity (`allot agy setup`: hook, MCP server, skill) |
| ? | Show every shortcut |
| Q | Quit |

## A fleet hub

See the [OpenAPI 3.1 contract](docs/hub-api.yaml) for routes, authentication and wire formats.

Agents that run on other machines (cluster VMs) use the same plans, so allot
can add every machine's usage up in one hub: `allot hub`, the same binary in
server mode, keeping its own database (`ALLOT_HUB_DB`, or `--db PATH`).

```sh
allot hub key add laptop          # prints an alk_ key once; the hub keeps its hash
allot hub alias main personal     # this machine's account "main" is the fleet's "personal"
allot hub serve --listen 0.0.0.0:17300 [--tls-cert FILE --tls-key FILE] [--no-metrics] [--oidc-issuer URL --oidc-audience AUD]
allot hub pools                   # each pool's headroom; * marks the one to route to
allot hub backup FILE             # a consistent copy of the database, while the hub runs
```

Each machine connects to it once; then its daemon pushes what it records on
every tick, named by project keys rather than its folders' paths, with the
account each response was answered as, as far as this machine knows. A push the hub doesn't take
(it's down, the machine is offline) is sent again later, and a resend is
taken once. When a project's name is put right, its usage is sent again and the
hub moves it to the new name.

```sh
echo "$KEY" | allot hub connect https://allot.example [--ca FILE]   # key on stdin; kept in ~/.config/allot/hub (0600)
allot hub push                    # push now, rather than on the daemon's next tick
allot hub disconnect
```

Use `https://` for a hub on another machine. Plain `http://` is only for
`localhost`, `127.0.0.0/8` or `[::1]`. An existing connection to another
machine over HTTP still works for this release, but warns once per run:
it sends the key unencrypted. Reconnect with `allot hub connect https://…`
before upgrading again.

`ALLOT_MACHINE` names the machine to the hub (its host name by default).
An agent in a container or VM has no daemon: it runs
[`allot-push`](docs/allot-push.md) after each turn instead, and reads the
fleet with the [headless `allot`](docs/headless.md). Each GitHub release
carries both, statically linked for Linux amd64.
Only what it needs to start is given on the command line; keys and account
names live in its database and change while it runs. Its API: `GET
/v1/health` (no key; 200 while its database file is still where it was opened
and answers a read, 503 when it doesn't; it only reads, so a full or read-only
disk still answers 200), `POST /v1/ingest` (a machine's messages, each with
its account, and plan readings; a resend is taken once), and `GET /v1/pools` (for each
pool, `<provider>-<account>`, the latest reading of each window, the headroom
on the tightest, its age and whether it is `stale`, and `recommended`: the
fresh pool with the most left, or `null` when none is fresh), and `GET
/v1/status?provider=P&account=A` (the account's report over every machine, in
the shape of `allot status --json`, with `machines` and when each last pushed;
the account goes by its name in the fleet, and usage whose account no machine
knew is left out), `GET /v1/budget?provider=P&account=A[&project=X][&priority=…][&group=G]`
(a dispatcher's check, below) and `POST /v1/select` (which account to start
work on, below). A pool is fresh
for 6 hours after its newest reading, or longer when its primary window's
reset has passed since that reading and every other window has reset too or
wasn't running (it counts as unused, at 0%, until something reads it again);
`allot hub fresh SECONDS` changes the 6 hours while the hub runs. Each needs `Authorization: Bearer alk_…`.

Each window in `/v1/pools` has, beside `window`, `percent`, `resetsAt` and
`at`, how its provider declares it and how its use compares with the time gone
in it: `label` and `shortLabel` (the window's id when the hub doesn't know
it), `primary`, `remaining` (percent left), `lengthSeconds`, `active` (it
hasn't reset), and for a running window of a known length `startedAt` (ms),
`pacePercent` (the share of the window gone) and `paceDelta` (`percent` minus
`pacePercent`; these are `null` otherwise). `paceStatus` is `idle` (not
running, or no length), `under` (more than 5 points behind), `on` (within 5),
`over` (more than 5 ahead) or `critical` (more than 15 ahead, or used up).

`GET /v1/pools`, and nothing else, also takes an OIDC token on the key
listener (`Authorization: Bearer <JWT>`), so an app that signs its users in
reads the pools without a hub key of its own. The token must be signed with
RS256 or ES256 by a key of the issuer's, have its `iss`, an `aud` (a string or
a list) that names one of the audiences, and an `exp` not past (`nbf`, when
it has one, not ahead), with a minute's leeway, and no `crit` header. A token
that isn't taken is answered 401, never 403, so the client fetches a new one
and retries; one whose key isn't known while the keys are being fetched is
answered 503 with `Retry-After: 1`. Other
routes, the listener for client certificates and `/metrics` (which shows such
a caller only the totals) don't take tokens. Options, or the environment:

| Option | Environment | |
|---|---|---|
| `--oidc-issuer URL` | `ALLOT_HUB_OIDC_ISSUER` | the `iss` tokens have (an `https://` URL); discovery is at `URL/.well-known/openid-configuration`, and its `issuer` must be exactly `URL` |
| `--oidc-audience AUD` (again, or `A,B`), `--oidc-audiences A,B` | `ALLOT_HUB_OIDC_AUDIENCES` | the audiences taken; needed with an issuer |
| `--oidc-ca-cert FILE` | `ALLOT_HUB_OIDC_CA_CERT` | more authorities (PEM) for the issuer's HTTPS, such as an internal CA |
| `--oidc-jwks-url URL` | `ALLOT_HUB_OIDC_JWKS_URL` | the keys' URL (`https://`), instead of discovering it |
| `--oidc-jwks-cache FILE` | `ALLOT_HUB_OIDC_JWKS_CACHE` | keeps the keys last fetched for this issuer, read at start when the issuer is away; not the hub's database |

The hub fetches the keys at start and every 15 minutes, and again (at most
every 30 seconds) when a token names a key it doesn't have, over HTTPS only
(a discovered keys' URL that stops answering is discovered again). A key set
that lists no usable key withdraws the keys; one that can't be fetched or
read leaves them as they were. It doesn't start when an issuer has no
audience (an audience option given empty doesn't fall back to the
environment), another `--oidc-*` option has no issuer, a URL isn't
`https://`, the key cache is the hub's database or a file beside it, or the
authorities can't be read.

The hub holds the fleet's projects, by their keys, to budgets of its own, kept
in its database and used from the next request:

```sh
allot hub budget set flow weekly=20 session=off   # a project's shares; WINDOW=off removes one
allot hub budget default weekly=5                 # every project without its own (default clear)
allot hub budget reserve weekly=10                # held back for reserve users (reserve clear)
allot hub budget reserve-user infra on
allot hub budget show [--json]                    # clear PROJECT removes a project's budget
```

`GET /v1/budget` says whether work of a `priority` (`low`, `normal` (the
default), `high`, `critical`) may start for a project (none: work that is no
project's, held only by the reserve) on that account, by the budget hook's rule
over every machine's usage: `verdict` is `ok`, `near`, `over` or `reserve`
(the worst window decides; with `group`, only the windows that count that
model family). Near holds `low`; over and the reserve hold `low` and
`normal`; `high` and `critical` start, and a reserve user is never held by
the reserve. `allow` is the answer, `resetsAt` (ms, or `null`) when the
windows behind the verdict reset, and `reason` says why in a few words. When
the account's readings are `stale` (or there are none), everything is allowed:
the check fails open. It and `/v1/status` answer 503 when the hub can't read
its budgets.

`POST /v1/select` picks the account to start work on among the ones a
dispatcher could use. The body names the `project`, `priority`, a `strategy`
and `candidates`, each an opaque `id`, a `tier` (`subscription`, the default,
or `overflow` (`api`): unmetered, for when no subscription may start) and
`{provider, account, group}`, under `allot` or at its top level:

```json
{"project": "flow", "priority": "normal", "strategy": "drain_soonest_reset",
 "candidates": [{"id": "work", "allot": {"provider": "p", "account": "work", "group": ""}},
                {"id": "api", "tier": "overflow", "allot": {"provider": "q", "account": "default"}}]}
```

Each subscription gets `/v1/budget`'s check over the windows its `group`
counts. The ones that may start come first, subscriptions before overflow,
and those with fresh readings before stale ones and accounts the hub has no
report of (which may start: fail-open). Among the fresh, an account whose
short window (6 hours or less) is 80% used or holds it yields to one with
room in its own; with `avoid_cold_start` (the default for
`drain_soonest_reset`) an account already running goes before one whose
start-on-use window hasn't started; then `drain_soonest_reset` takes the one
whose longest window resets first (so what is left of it isn't lost),
`balance` the one with the most headroom, and `sequential` keeps the
dispatcher's order. Held accounts go by the earliest reset. The answer has
`allow`, the `selected` candidate (`null` when none may start; `resetsAt` is
then the first reset that lets one), its `verdict`, `fresh`, `stale` and
`reason`, and `ranked`: every candidate in order, each with its own `allow`,
`verdict`, `headroom`, `resetsAt` and `windows` (`percent`, `resetsAt`,
`active`).

`GET /metrics`, on the key listener, is in Prometheus' text format. With no
key it has the totals: requests by route and status
(`allot_hub_requests_total`), responses and readings taken from pushes, whether
the database answers, and the number of pools. Each pool's own series name its
account, so they come only with a key, as `/v1/pools` does: its headroom on the
tightest window (`allot_hub_pool_headroom_percent`), age in seconds and
freshness. `--no-metrics` turns it off. A scrape with a key of its own
(`allot hub key add prometheus`):

```yaml
scrape_configs:
  - job_name: allot-hub
    scheme: https
    authorization:
      credentials_file: /etc/prometheus/allot-hub.key   # the alk_ key, alone
    static_configs:
      - targets: ["hub.example:17300"]
```

A remote keyed scrape needs TLS — either on the hub itself (`--tls-cert` and
`--tls-key`) or on a TLS-terminating proxy in front of it; an HTTP-to-HTTPS
redirect does not protect the first request. Without `--tls-cert` the key
listener speaks plain HTTP, for a proxy in front that terminates TLS.

`allot hub backup FILE` copies the database as it is at one moment (`VACUUM
INTO`) while the hub goes on taking pushes; the database stays in WAL mode. The
copy is made in a private directory beside FILE and renamed over it, so FILE is
never half a copy, and a hub opens it as it is (`--db FILE`). It refuses a FILE
that is the database itself (or its `-wal` or `-shm`), and a `--db` with no
database there.

### In a container

Each release publishes the hub as an image, `ghcr.io/kazw/allot-hub`, tagged
with its version (`vX.Y.Z`) and `latest`. It runs `allot hub serve --listen
0.0.0.0:17300` as an unprivileged user (uid 10001), with its database at
`ALLOT_HUB_DB=/data/hub.db` on the `/data` volume. Its arguments are `allot
hub`'s, so every setting is a flag or an environment variable:

```sh
docker volume create allot-hub
docker run --rm -v allot-hub:/data ghcr.io/kazw/allot-hub key add laptop
docker run -d --name allot-hub -v allot-hub:/data -p 127.0.0.1:17300:17300 ghcr.io/kazw/allot-hub
docker exec allot-hub allot hub backup /data/hub-backup.db
# With the listener for client certificates; the files come in on a volume of their own:
docker run -d -v allot-hub:/data -v /path/to/certs:/certs:ro -p 17301:17301 ghcr.io/kazw/allot-hub \
  serve --listen 0.0.0.0:17300 --mtls-listen 0.0.0.0:17301 --mtls-cert /certs/hub.crt \
  --mtls-key /certs/hub.key --mtls-client-ca /certs/ca.crt --mtls-san-suffix agents.example
```

`/data` must be writable by uid 10001. A named volume, as above, is; a
directory on the host bind-mounted there needs `chown 10001:10001 DIR` first.

GHCR makes a new package private: after the image's first release, make
`allot-hub` public once in the package's settings, or `docker pull` needs a
login.

Its `HEALTHCHECK` asks `ALLOT_HUB_HEALTH_URL` (`http://127.0.0.1:17300/v1/health`):
set it too when the key listener moves to another port or gets `--tls-cert`
(an `https://` URL). Build the image yourself with `docker build -f
container/Dockerfile --build-arg ALLOT_VERSION=X.Y.Z .` from the repository.

Agents in a cluster can show a client certificate instead of a key, on a
listener of its own (TLS 1.3):

```sh
allot hub serve --listen 127.0.0.1:17300 --mtls-listen 0.0.0.0:17301 --mtls-cert FILE --mtls-key FILE \
  --mtls-client-ca FILE --mtls-san-suffix agents.example
allot hub policy import policy.hujson   # or: check FILE, show
```

The key listener (`--listen`) here speaks plain HTTP, so it stays on the
loopback. To reach it from other machines, give it `--tls-cert` and
`--tls-key`, or put a proxy that terminates TLS in front of it, and let only
the machines that push reach its port.

The certificate of the agent `shop-lead` has the DNS name
`shop-lead.agents.example`, and that agent pushes only as the machine
`shop-lead`. What it may do is in the policy, kept in the hub's database: a new
one counts from the next request, and without one no certificate may do
anything. Renewed files (the hub's certificate and key, and the client CA)
are picked up within a minute, without a restart. Only the certificate's DNS
names count; its common name never does.

```jsonc
{
  "groups": {"agents": ["shop-*", "docs-lead"]},
  // Sections of other services in the same file are ignored.
  "allot": [
    {"principals": ["group:agents"], "capabilities": ["usage:push"]},
    {"principals": ["docs-lead"], "capabilities": ["readings:push"]},
    {"principals": ["dispatcher"], "capabilities": ["usage:read"]},  // or "*" for all three
  ],
}
```

`usage:push` sends responses; `readings:push` sends the plan's readings too,
which set every pool's headroom and so the pool `recommended` to everyone. A
push that carries readings from an agent without `readings:push` is refused
whole (403), and nothing of it is kept. `allot-push` sends no readings, so
`usage:push` is all it needs. A key may do everything.

A response belongs to the machine that pushed it first, and only that machine
can correct it (a new project name, an account it didn't know). A session is
one machine's too: what another machine pushes about a session of the same
name never changes whose this machine's usage was. Responses a hub took
before it kept who pushed them are given, when it upgrades, to the one
machine whose readings name their session; where no machine's do, or more
than one's, they belong to none, and no push can correct them. Going back to
an older allot after that upgrade isn't supported.

Machine names are one namespace for keys and certificates alike: a key's
machine is the one its pushes name, a certificate's is its DNS label, and the
hub takes the same name as the same machine. Give each agent a name no key
pushes as. A machine that may push usage may also say which account each
response was answered as; the hub doesn't limit a machine to some accounts,
so give `usage:push` only to agents you trust to report every account.

## Build

Qt 6 and GCC come from Omarchy's packages (the installed binary links the
system Qt); mise pins the tools the tasks use. `mise run lint` also needs `clang` (clang-tidy, clang-format) and `clazy`
from the system packages, which have to match the system LLVM and Qt.

```sh
mise run doctor     # check the system build dependencies
mise run build      # build/app/allot
mise run test       # Qt Test unit suite, then the shell suite in tests/cli
mise run lint       # compiler warnings, clang-tidy, clazy, cppcheck, clang-format, qmllint, actionlint, shellcheck
mise run install    # makepkg -fsi: the binary, launcher entry, icon, and user service
systemctl --user enable --now allot
allot claude setup
```

## Files

| Path | What |
| --- | --- |
| `~/.local/state/allot/allot.db` | Responses, plan readings, calibration, and the budgets, names, merges and reserve (SQLite), one set of rows per provider |
| `~/.local/state/allot/hub.db` | A hub's database (`allot hub`): every machine's usage, its keys' hashes, account names |
| `~/.config/allot/hub` | The hub this machine pushes to: its URL and key (mode 0600) |
| `~/.config/allot/budgets.json` | Taken into the database when it appears, then moved aside to `budgets.json.imported` |
| `~/.local/state/allot/agy-usage.json` | The last `agy usage --json` answer, refreshed by the daemon |
| `~/.gemini/antigravity-cli` | Antigravity's transcripts, which allot reads (`ALLOT_AGY_DIR` moves `~/.gemini`) |
