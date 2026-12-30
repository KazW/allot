# allot-push

`allot-push` sends an agent's usage to an [allot hub](hub.md)
from a machine without a desktop, such as a container or a VM. It reads the
agent's own transcripts, sends what is new, and exits. It needs no Qt and no
database: only libcurl and a folder that lasts.

Run it after each of the agent's turns, and once more before the machine goes
away. It finishes within 12 seconds. `mise run build` makes
`build/push/allot-push`; each GitHub release carries it, statically linked, as
`allot-push-linux-amd64.xz` (see [the headless allot](headless.md)).

With `--json`, stdout reports `{"ok":true}` or `{"ok":false,"error":"..."}` instead of per-provider counts.

## Set it up

Everything comes from its environment. No variable holds a secret: keys and
certificates are files, named by their paths.

| Variable | Meaning |
|---|---|
| `ALLOT_HUB_URL` | Required. Use `https://` even with client certificates. `http://` is allowed only for `localhost`, `127.0.0.0/8` or `[::1]` (e.g. `http://127.0.0.1:17300`). |
| `ALLOT_CLIENT_CERT`, `ALLOT_CLIENT_KEY` | A client certificate and its key (PEM). Default: `ADJUTANT_TLS_CERT`, `ADJUTANT_TLS_KEY` |
| `ALLOT_CA_CERT` | What to trust instead of the system's authorities. Default: `ADJUTANT_TLS_CA` |
| `ALLOT_TOKEN_FILE` | A file holding an `alk_` key, used instead of a certificate |
| `CLAUDE_CONFIG_DIR` | Claude Code's folder |
| `ADJUTANT_STATE_DIR` | Adjutant native state, including ChatGPT sign-in usage (see below) |
| `ADJUTANT_GEMINI_DIR` | Antigravity's folder |
| `ALLOT_ACCOUNT` | The account the agent is signed in to. Default: `ADJUTANT_ACCOUNT`. Without either the hub stores the usage but can't count it towards a plan |
| `ALLOT_PROJECT` | The project. Default: the name of the `origin` remote, then of the folder, of `ADJUTANT_WORKSPACE` (or the current folder) |
| `ALLOT_MACHINE` | This machine's name. With a certificate it is optional: left out, the hub takes the name it reads in the certificate (see below); set, it must be that name. With `ALLOT_TOKEN_FILE` it is required. Default: `ADJUTANT_AGENT_NAME` with `ALLOT_TOKEN_FILE`, none with a certificate |
| `ALLOT_SINGLE_RUN` | `1` only when the Claude and Antigravity folders hold the transcripts of this one Flow run and nothing else (see [below](#which-run-used-it)). Default: unset |
| `ALLOT_STATE_DIR` | Where it keeps how far it got, readable by its own user alone. Default: `allot` in `ADJUTANT_STATE_DIR` |

For certificate identity and the required `usage:push` grant, see [hub policy](hub.md#client-certificates).

Set at least one agent folder. For Adjutant native, `ADJUTANT_STATE_DIR`
is enough; no Claude or Gemini folder is needed.

## ChatGPT sign-in

Both `allot-push` and the desktop `allot` read complete lines from
`$ADJUTANT_STATE_DIR/usage/YYYY-MM.jsonl` (UTC), across all months. Only
`openai-chatgpt` responses count, not API-key usage or other providers.
Keep the state directory across runs. An unfinished line waits for its newline.

Each response keeps its own account, not the agent's current `ADJUTANT_ACCOUNT`.
Set `ALLOT_ACCOUNT` only to override **all** newly read records. Set `ALLOT_PROJECT`
to the project name or `ADJUTANT_WORKSPACE` to its checkout (origin name,
then folder name). Without these, the project is `unknown`, not the folder
where the push happens to run. A missing account is also `unknown`.

```sh
allot scan --provider openai-chatgpt
allot status --provider openai-chatgpt --json
allot status --provider openai-chatgpt --fleet --account work --json
```

Local status scans first and lists accounts and their projects. Use `--account`
to filter locally; fleet status requires it. The daemon and `allot hub push`
also scan and push when `ADJUTANT_STATE_DIR` is set. Totals are all-time:
`input` excludes `cacheRead`, `output` includes reasoning, and `total` counts
both input categories and output once. There are no plan windows, estimated
costs or resets for this source; the hub lists each account as a
[pool](hub.md#get-v1pools) by its recent tokens and the limits it hits.

`allot-push` also reads the limits, from complete lines of
`$ADJUTANT_STATE_DIR/limits/YYYY-MM.jsonl` (UTC): `time`, `session_id`,
`provider`, `account`, `model`, `error_code` and optionally `retry_after`
(seconds or an HTTP date), `resets_at` (an RFC 3339 UTC time ending in `Z`)
and `resets_in_seconds` (an integer). Lines without a time, an account or an error code,
and those of other providers, are skipped. Each is sent once and never counts
as usage. The hub [refuses](hub.md) the limits of an account this machine has
sent no usage for, such as one hit on its very first request; they aren't sent
again, as the usage that would admit them also ends the limit. The desktop `allot` doesn't send limits.

The last two say when the plan resets. Adjutant records them from v0.96.0, and
only when the provider sends them, which OpenAI doesn't document for these
limits: expect them to be missing. `resets_at` counts first, then `time` plus
`resets_in_seconds`; one that is invalid or not after `time` is skipped. Only
when one is present does the hub end the limit at that time; otherwise it uses
its [default hold](hub.md#get-v1pools).

Update the hub first: one
too old to take limits makes the push exit with 1, after sending the usage,
and they are kept for later.

## Which run used it

A response or limit can say which agent, runtime and Flow run it belongs to, in
an `attribution` of its own (`UsageAttribution` in `workfort.allot.v1`):
`agentId`, `runtime`, `flowTeamId`, `flowProjectId`, `flowInstanceId`,
`flowWorkItemId`, `flowWorkerRunId` and `turnId`. What isn't known is left out,
never guessed, and all usage is sent and counted either way.

**ChatGPT sign-in.** Adjutant writes these on each line of `usage/` and
`limits/` (`agent_id`, `runtime`, `flow_team_id`, `flow_project_id`,
`flow_instance_id`, `flow_work_item_id`, `flow_worker_run_id`, `turn_id`), and
each line is sent with its own. A line without them, such as one from an older
Adjutant, is sent without. The environment never fills them in.

**Claude Code and Antigravity.** Their transcripts name neither an agent nor a
run, and the environment names only those that call `allot-push`. So what their
responses are sent with depends on `FLOW_WORKER_RUN_ID`:

| `FLOW_WORKER_RUN_ID` | Sent with each response |
|---|---|
| unset: a persistent machine, such as an ACP VM | `agentId` and `runtime`, when `ADJUTANT_AGENT_ID` is set; otherwise no `attribution` |
| set, with `ALLOT_SINGLE_RUN=1`: a Flow worker with folders of its own | `agentId`, `runtime`, `flowWorkerRunId` and the other `flow` fields, where set |
| set, without it: a Flow worker whose folders others may share | no `attribution` |

- `agentId` is `ADJUTANT_AGENT_ID` and `runtime` is `ADJUTANT_RUNTIME` (`acp`
  is sent as `adjutant-acp`). On a persistent machine the folders must be that
  one agent's: don't set `ADJUTANT_AGENT_ID` for folders that agents share. No
  `flow` field is sent from there, even if `FLOW_TEAM_ID`, the others or
  `ALLOT_SINGLE_RUN` are set.
- The other `flow` fields come from `FLOW_TEAM_ID`, `FLOW_PROJECT_ID`,
  `FLOW_INSTANCE_ID` and `FLOW_WORK_ITEM_ID`.
- With `ALLOT_SINGLE_RUN=1`, whoever starts `allot-push` vouches that
  `CLAUDE_CONFIG_DIR` and `ADJUTANT_GEMINI_DIR` hold this one run's transcripts
  alone, as on an ephemeral machine with folders of its own. Never set it for a
  shared mount (even one that starts empty), a machine that lasts, or a rescan
  of old transcripts. Only exactly `1` counts.

They never get a `turnId`. No folder is read that isn't named by its variable.

The desktop `allot` sends no `attribution`.

## What it sends

Each response's id, time, model, token counts and session, with the account,
project and machine names above, and each ChatGPT limit's time, session, model,
error code, retry time and, when known, plan reset time; each with
[the agent and run it belongs to](#which-run-used-it) when those are known. Never a path, a prompt or an answer. It doesn't
send the plan's percentages; those come from a machine running allot itself.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | The hub has everything |
| 1 | Something couldn't be read or wasn't sent; the next run tries again. The reason is on stderr |
| 2 | It isn't set up; stderr says what is missing |
