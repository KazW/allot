# Fleet rollup (design)

Status: draft for review. Nothing here is built yet.

allot measures each project's share of an AI agent's plan on one machine.
Agents now also run in cluster VMs, where the laptop's transcript scanning
can't see them. This design adds a fleet rollup: every machine's usage flows
into one hub, which totals it per account and per project. The bar widget and
the window can then show either this machine or the whole fleet. allot stays
a standalone desktop app: with no hub configured, nothing changes.

## Goals

- One total per account (Claude Main, Claude Work, the Google account), and
  per project within each account, across the laptop and every VM.
- The laptop's bar widget and window can switch between this machine and the
  fleet.
- Budgets and the reserve can be checked against fleet totals, so a dispatcher
  (Flow) can ask whether a project may start more work.
- Nothing is lost when a VM is reaped. A machine that is offline catches up
  when it comes back.

Not in scope for the first slices: a web UI, cost in currency, and local GPU
inference (a `local` bucket can be added later in the same shape).

## Project labels

A project is labelled today by its folder path (with renames and merges on
top). In a VM the folder is always `/workspace`, so the path says nothing.
From now on a project's key is:

1. `ALLOT_PROJECT`, if the agent's environment sets it (Adjutant can set it per
   agent);
2. otherwise the basename of the repository's `origin` remote, without `.git`
   (`git.prv.mltvs.net/kazw/allot.git` and `github.com/KazW/allot` both give
   `allot`);
3. otherwise the folder name, as today.

Worktrees already resolve to the project they came from (`ProjectResolver`),
and that stays. Existing renames and merges are keyed by path today. A
migration maps each known path to its new key, and renames and merges follow
it, so the laptop's history keeps its labels. Two folders with the same repo
name become one project, which is what merging did by hand.

The resolver lives behind the existing `ProjectResolver` port: the git lookup
is an adapter (`infra/workspace`), and the core sees only the key.

## Where usage comes from

Each machine already turns its transcripts into messages (`UsageSource`) and
records plan readings (`PlanSource`). The fleet adds one adapter on each side.

**Push (every machine with a hub configured).** The daemon sends what it has
recorded and the hub hasn't acknowledged yet:
- each message: provider, account, project key, model, token counts, time,
  session id, machine id;
- each reading: provider, account, window, percent, resets-at, source, time.

The machine keeps a cursor (the last row the hub acknowledged), so pushes are
incremental and resume after an outage. Rows carry stable ids (machine id plus
the local row key), so a resend is idempotent.

**Inside a VM.** Adjutant runs the claude and agy binaries. Two options are
open, to settle with Adjutant:
- a headless allot daemon next to each agent, reading that agent's transcripts
  and pushing, exactly as on the laptop; or
- Adjutant reporting per-turn usage itself through the same ingest API.

The first needs no new code in Adjutant and keeps one attribution logic. The
second avoids a second process per VM. Either way the hub sees the same rows.

**Accounts in a VM.** Each pushed row names the account the agent ran as. On
the laptop that comes from Omarchy's seat history (0.15.5). In a VM it comes
from the agent's own login (its config dir), or from Adjutant.

## The hub

The hub is allot itself in server mode (`allot hub`), the same binary and the
same core, with:
- an ingest endpoint for messages and readings (`POST /v1/ingest`);
- read endpoints that serve what `status --json`, `accounts --json` and
  `budget_status` compute today, over the fleet's rows
  (`GET /v1/status?account=…`, `GET /v1/budget?project=…`);
- `GET /v1/health`, unauthenticated, with no secrets.

Storage is the same SQLite schema plus a machine column. Calibration (the
token-to-percent fit) runs on the hub over all machines' messages and
readings. That is more accurate than any single machine's fit, because the
plan's percent counts every machine.

Following the WorkFort service contract:
- **Placement:** a container on `boxite`, at `https://allot.prv.mltvs.net`,
  next to hive, flow and combine, so it outlives worker VMs.
- **Two listeners:** HTTPS with `Authorization: Bearer alk_…` keys (stored
  hashed; issued by `allot hub key …`) for the laptop; and mTLS on a cluster
  port, verifying Step B client certificates, taking the principal from the
  SAN, and authorizing it against a HuJSON policy.
- **Credentials on a VM:** cert, key and CA files mounted under
  `/run/secrets/`. Environment variables hold only their paths (`ALLOT_URL`,
  `ALLOT_CA_CERT`, `ALLOT_CLIENT_CERT`, `ALLOT_CLIENT_KEY`). allot opens the
  files itself, and no key passes through a shell.
- **Settings:** per the WorkFort rule, everything that isn't needed to start
  (budgets, the reserve, keys, retention) lives in the hub's database and can
  be changed at runtime. budgets.json moves into the database at the same
  time, on the hub and on the desktop.

The HTTP server is Qt's (`QHttpServer`), an adapter in `infra/http`. The core
stays std-only.

## The desktop

- **Settings:** a hub URL and a key file (`~/.config/allot/hub`, mode 0600).
  Without them allot behaves exactly as now.
- **Window and bar:** a switch between *This machine* and *Fleet*. Fleet reads
  the hub's status and shows the same donut and project list. Offline, Fleet
  shows the last fleet numbers it fetched, marked as stale. *This machine*
  always works.
- **Budget hook and MCP:** with a hub configured, `budget_status` asks the hub
  first, so a project's budget counts its fleet usage. If the hub doesn't
  answer within a short timeout, it falls back to local numbers, so the hook
  never blocks an agent.

## Flow's dispatch check

`GET /v1/budget?project=P&priority=low|normal|high|critical` answers `ok`,
`near`, `over` or `reserve`, and whether that priority may start. The rule is
the one the budget hook applies today, plus priority: `near` defers `low`;
`over` and `reserve` hold `normal` and `low`; `critical` and reserve users
always run.

## Slices

1. **Project keys:** the resolver, the migration of renames and merges, and the
   desktop showing repo names. Useful on its own.
2. **Settings in the database:** budgets.json and the reserve move into SQLite,
   with the CLI and window unchanged on the surface.
3. **Hub, read-only:** `allot hub` with ingest, status and health over one
   listener with alk_ keys. Push from the laptop.
4. **Fleet view:** the window and bar switch, and stale handling.
5. **Cluster:** the mTLS listener, the HuJSON policy, the VM-side daemon or
   Adjutant reporting, and deployment on boxite.
6. **Dispatch check** for Flow.

Each slice ships through the usual PR, CI and release path.

## Open questions

- With Adjutant: daemon per agent, or Adjutant reports usage? Where the
  transcripts live in a VM, and how each agent's account is known.
- Does Flow want project keys to be Flow project ids instead of repo names?
- Retention on the hub: keep every message, or roll up per hour after a while?
