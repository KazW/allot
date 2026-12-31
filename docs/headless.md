# The headless allot

The headless `allot` is the desktop allot's fleet commands for a machine
without a desktop, such as a cluster VM or a container: what an
[allot hub](hub.md) says of each account's plan, and of the
pools work can be routed to. It reads the hub and nothing else. It needs no Qt
and no database, keeps nothing, and is set up through its environment, like
[`allot-push`](allot-push.md), which sends the agent's usage to the same hub.

`mise run build` makes `build/headless/allot`. Every GitHub release carries
both programs for Linux amd64, statically linked, so they run on any
distribution:

| Asset | What it is |
|---|---|
| `allot-linux-amd64.xz` | The headless `allot` |
| `allot-push-linux-amd64.xz` | `allot-push` |
| `SHA256SUMS` | `sha256sum` of both, to check them with `sha256sum -c` |

`mise run build-portable` builds them the way the release does (with
`ALLOT_STATIC=1`, in Alpine). The static libcurl trusts the authorities in
`/etc/ssl/certs/ca-certificates.crt` (or `SSL_CERT_FILE`); `ALLOT_CA_CERT`
names others.

## Set it up

| Variable | Meaning |
|---|---|
| `ALLOT_HUB_URL` | Required. Use `https://` even with client certificates. `http://` is allowed only for `localhost`, `127.0.0.0/8` or `[::1]` (e.g. `http://127.0.0.1:17300`). |
| `ALLOT_TOKEN_FILE` | A file holding an `alk_` key |
| `ALLOT_CLIENT_CERT`, `ALLOT_CLIENT_KEY` | A client certificate and its key (PEM), when there is no token file. Default: `ADJUTANT_TLS_CERT`, `ADJUTANT_TLS_KEY` |
| `ALLOT_CA_CERT` | What to trust instead of the system's authorities. Default: `ADJUTANT_TLS_CA` |
| `ALLOT_PROVIDER` | The provider to show without `--provider`. Default: Claude Code's, or the first the hub has when it has none of that |
| `ALLOT_ACCOUNT` | The account to show without `--account`. Default: the hub's first of the provider |

For the `usage:read` certificate grant, see [hub policy](hub.md#client-certificates).

## Commands

```bash
allot status [--json] [--all] [--provider ID] [--account ID]   # a plan's windows; --all adds each project's share
allot accounts [--json] [--provider ID]                       # the accounts the hub has pools for
allot hub status [--json]                                     # the hub's address, and whether it answers
allot hub pools [--json]                                      # every pool and its headroom
allot skills list [--json]                                    # the skills it carries: how to use it, for an agent
allot skills show NAME [--json]                               # a skill's whole Markdown
allot --version
allot --help
```

Except for `skills`, they print what the desktop allot's `status --fleet`,
`accounts --fleet` and `hub pools` print, and take `--fleet` and
`--fresh` too, which change nothing here: every read asks the hub. What `--json`
prints differs by command:

| Command | `--json` prints |
|---|---|
| `status` | The hub's `/v1/status` JSON for the account, with `"fleet": true`, `"stale"` and `"fetchedAt"` (an ISO 8601 time) added |
| `hub pools` | The hub's `/v1/pools` JSON, as it is |
| `accounts` | An object made from the pools the hub lists for the provider: `{"accounts": [{"id", "label", "name", "plan": "", "primary": false, "active"}...], "active": ID, "fleet": true, "stale": false, "fetchedAt": TIME}` |
| `hub status` | An object of its own: `{"configured": true, "url": URL, "reachable": BOOL}`, with `"error"` when the hub doesn't answer |
| `skills list` | `[{"name", "description"}...]` |
| `skills show` | `{"name", "description", "content"}`, with the Markdown in `content` |

There is no older answer to fall back on: when the hub can't be reached, the
command fails. Any other command (`daemon`, `hub serve`, `budgets`, setup...) belongs
to the desktop allot and is refused, with `{"ok": false, "error": ...}` under
`--json`.

The skills are part of the program, so an agent can read them with no hub set
up, no network and no files beside it: `allot skills show
allot-agent-quickstart` is the place to start. Only the headless `allot` has the
command. Their text is in `skills/*.md`; after changing it, run
`mise run embed-skills`, which writes it into `src/headless/skilltexts.cpp`.

## Exit codes

| Code | Meaning |
|---|---|
| 0 | Done |
| 1 | The hub can't be reached, refused, or has no such account |
| 2 | Not set up, or a command, option or skill it doesn't have |
