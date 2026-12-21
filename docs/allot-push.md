# allot-push

`allot-push` sends an agent's usage to an [allot hub](../README.md#a-fleet-hub)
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
| `ALLOT_STATE_DIR` | Where it keeps how far it got, readable by its own user alone. Default: `allot` in `ADJUTANT_STATE_DIR` |

With a certificate, the hub takes the machine's name from the certificate's DNS
name under the suffix it was started with (`--mtls-san-suffix`): the one label
before the suffix, in lower case. With the suffix `agents.example`, a
certificate for `shop-lead.agents.example` (or `Shop-Lead.agents.example`) is
the machine `shop-lead`. Leave `ALLOT_MACHINE` unset and allot-push sends no
name, so the hub files the usage under `shop-lead`; set it, and it must be
`shop-lead`: the hub refuses a push that names another machine. The hub's policy needs to give the
agent `usage:push`, and nothing more: allot-push sends no plan readings.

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
costs, resets or quota pools for this source.

## What it sends

Each response's id, time, model, token counts and session, with the account,
project and machine names above. Never a path, a prompt or an answer. It doesn't
send the plan's percentages; those come from a machine running allot itself.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | The hub has everything |
| 1 | Something couldn't be read or wasn't sent; the next run tries again. The reason is on stderr |
| 2 | It isn't set up; stderr says what is missing |
