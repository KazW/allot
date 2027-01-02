# Running and calling allot-hub

The hub combines usage from many machines and answers two different questions:
which account has room left, and whether a particular job may start. Use
`/v1/pools` for the first and `/v1/budget` or `/v1/select` for the second.
See the [OpenAPI contract](hub-api.yaml) for complete request and response schemas.

## Start a local hub

Each release publishes the hub as an image, `ghcr.io/kazw/allot-hub`, tagged
with its version (`vX.Y.Z`) and `latest`. It runs `allot hub serve --listen
0.0.0.0:17300` as an unprivileged user (uid 10001), with its database at
`ALLOT_HUB_DB=/data/hub.db` on the `/data` volume. Its arguments are `allot
hub`'s, so every setting is a flag or an environment variable:

```sh
image=ghcr.io/kazw/allot-hub:latest
docker volume create allot-hub
docker run -d --name allot-hub -v allot-hub:/data -p 127.0.0.1:17300:17300 "$image"
# Run administrative commands against the same database:
admin() { docker exec allot-hub allot hub "$@"; }
```

`/data` must be writable by uid 10001. A named volume, as above, is; a
directory on the host bind-mounted there needs `chown 10001:10001 DIR` first.

To supply flags, put the whole command after the image, starting with
`serve --listen 0.0.0.0:17300`. Mount certificate files read-only. Without
Docker, run `allot hub serve`; `--listen HOST:PORT` defaults to
`127.0.0.1:17300` and you can substitute `allot hub` for `admin` below.

The key listener uses plain HTTP unless you supply both `--tls-cert FILE`
and `--tls-key FILE`. Keep HTTP private, including on the container network.
For remote clients use HTTPS from the first request, directly or through a
TLS-terminating proxy. A redirect cannot protect a key already sent.
`--no-metrics` disables scraping on both listeners. The optional certificate
listener and OIDC settings are described under authentication below.

The container checks `ALLOT_HUB_HEALTH_URL` (default
`http://127.0.0.1:17300/v1/health`) every 30 seconds, with a 5-second
timeout, 10-second start period and three retries. Update the URL when
changing the port or enabling HTTPS. The loopback check skips certificate
verification; remote clients should not.

### Database and backup

`--db PATH` overrides `ALLOT_HUB_DB` for server and administration commands.
Outside the container the fallback is `hub.db` in `ALLOT_STATE_DIR`, otherwise
in `$XDG_STATE_HOME/allot` (normally `~/.local/state/allot`). Keep this SQLite
database separate from the desktop database. Back up before upgrades:

```sh
admin backup /data/snapshot.db
docker cp allot-hub:/data/snapshot.db ./snapshot.db
```

`allot hub backup FILE` copies the database as it is at one moment (`VACUUM
INTO`) while the hub goes on taking pushes; the database stays in WAL mode. The
copy is made in a private directory beside FILE and renamed over it, so FILE is
never half a copy, and a hub opens it as it is (`--db FILE`). It refuses a FILE
that is the database itself (or its `-wal` or `-shm`), and a `--db` with no
database there.

Protect snapshots like the live data. Restore to a new path on writable
storage, then start the replacement server with `serve --db PATH`.

## Authentication

### Hub keys

`alk_` bearer keys have **no individual scopes**. Each live key grants all
HTTP actions on the key listener, including pushes and per-pool metrics.
Use separate names for independent revocation. The database keeps a hash;
capture the only copy of the secret directly in a new private file:

```sh
umask 077
admin key add collector > collector.key
admin key list
```

When retiring the client, run `admin key revoke collector`. For rotation,
create a differently named key, switch the client, then revoke the old one.

On a desktop, connect once. The daemon pushes on each tick and retries
failed pushes. It sends project keys rather than folder paths, and the
account for each response when known. A corrected project name moves the
usage on the next push. Use HTTPS except on loopback.

```sh
allot hub connect https://hub.example < collector.key   # optional: --ca FILE
allot hub push                    # push now, rather than on the daemon's next tick
allot hub disconnect
```

To use the hub's [certificate listener](#client-certificates) instead, name
a client certificate and its key. Nothing is read from stdin then:

```sh
allot hub connect https://hub.example:17301 --cert client.crt --key client.key   # optional: --ca FILE
```

Both files are PEM, the key EC or RSA without a passphrase. The connection
keeps their absolute paths, never what is in them, and each push reads them
again, so a renewed certificate needs no reconnecting or restart. While a
file is missing or can't be read, the push fails with the reason and the
daemon tries again on its next tick. The URL has to be `https://`, on
loopback too.

The hub takes the machine's name from the certificate, so `ALLOT_MACHINE`
isn't used. A desktop pushes plan readings, so its principal needs both
`usage:push` and `readings:push` in the hub's policy; without the second the
hub refuses the whole push. To show the fleet on the desktop too
(`allot status --fleet`, or the window), add `usage:read`.

The daemon reads every account's status back from the hub on each tick, about
every 30 seconds. `allot status --fleet`, `allot accounts --fleet` and the
bar widget show an answer less than 45 seconds old without asking the hub
again; `--fresh` makes the two commands ask it, and so does a right click on the
widget. The window shows the last answer it has at once, then does the same;
while it is open it asks the hub itself every 20 seconds, and on R.

A response belongs to the machine that pushed it first. Moving a connected
desktop to a certificate with a different name makes it another machine to
the hub, so it can't correct its older responses any more. To keep that, give
the certificate the name the desktop already pushes as; names from
certificates are lowercase, so one with capitals can't be matched.

The desktop stores the connection in `~/.config/allot/hub` (0600).
`ALLOT_MACHINE` names the machine to the hub when it connects with a key (its host name by default).
An agent in a container or VM has no daemon: it runs
[`allot-push`](allot-push.md) after each turn instead, and reads the
fleet with the [headless `allot`](headless.md). Each GitHub release
carries both, statically linked for Linux amd64.

### Client certificates

Agents in a cluster can show a client certificate instead of a key, on a
listener of its own (TLS 1.3):

```sh
allot hub serve --listen 127.0.0.1:17300 --mtls-listen 0.0.0.0:17301 --mtls-cert FILE --mtls-key FILE \
  --mtls-client-ca FILE --mtls-san-suffix agents.example
```

Supply all five `--mtls-*` options together. The separate TLS 1.3+ listener
requires a trusted client certificate even for health. Trust failures stop
the handshake. With suffix `agents.example`, the DNS SAN
`Node-7.agents.example` gives the lowercase machine and principal `node-7`.
Only a single non-wildcard label immediately below the suffix qualifies;
the common name does not. No matching SAN means 401. Omit `machine` on
certificate pushes or match that name exactly (otherwise 403).

The server reloads renewed certificate, key and client CA files within a
minute. Check then import a policy with `allot hub policy check FILE` and
`allot hub policy import FILE` against the serving database. Changes apply
on the next request; missing or unreadable policy denies all capabilities.
For example, this policy lets one machine submit usage and readings and
another read pools, status, budgets, selections and per-pool metrics:

```json
{"allot":[
  {"principals":["node-7"],"capabilities":["usage:push","readings:push"]},
  {"principals":["reader"],"capabilities":["usage:read"]}
]}
```

`*` grants all capabilities. Ingest always needs `usage:push`; a nonempty
readings array also needs `readings:push` or the **whole** batch fails with
403. `allot-push` only needs the former. Use curl with
`--cert client.crt --key client.key --cacert ca.crt` on this listener
instead of the bearer header below.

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

### OIDC bearer tokens

Only `GET /v1/pools` on the key listener accepts an OIDC access token
(`Authorization: Bearer <JWT>`). This lets a signed-in user read headroom
without a full-access key. The hub requires an RS256 or ES256 signature,
the configured `iss`, a matching `aud` (string or list), and `exp`. It
allows 60 seconds of clock skew for expiry and optional `nbf`. Tokens with
a `crit` header are rejected. On 401, refresh the token; on 503 during key
retrieval, respect `Retry-After: 1`.

Set these on `serve`. Flags override the environment.

| Option | Environment | Purpose |
|---|---|---|
| `--oidc-issuer URL` | `ALLOT_HUB_OIDC_ISSUER` | the `iss` tokens have (an `https://` URL); discovery is at `URL/.well-known/openid-configuration`, and its `issuer` must be exactly `URL` |
| `--oidc-audience AUD` (again, or `A,B`), `--oidc-audiences A,B` | `ALLOT_HUB_OIDC_AUDIENCES` | the audiences taken; needed with an issuer |
| `--oidc-ca-cert FILE` | `ALLOT_HUB_OIDC_CA_CERT` | more authorities (PEM) for the issuer's HTTPS, such as an internal CA |
| `--oidc-jwks-url URL` | `ALLOT_HUB_OIDC_JWKS_URL` | the keys' URL (`https://`), instead of discovering it |
| `--oidc-jwks-cache FILE` | `ALLOT_HUB_OIDC_JWKS_CACHE` | keeps the keys last fetched for this issuer, read at start when the issuer is away; not the hub's database |

Set issuer and audience together. Provide readable CA files and keep the
JWKS cache separate from the database and SQLite sidecars. The hub fetches
keys over HTTPS at startup, every 15 minutes, and on unknown key IDs (at
most once per 30 seconds). A failed fetch leaves existing keys in place;
a valid set with no usable keys withdraws them.

## Call the API

Run these Bash examples in order on a disposable hub with `curl` and `jq`.
`call` reads the key from disk and passes the header through a pipe, not
in process arguments. For OIDC on pools only, substitute a JWT file.

```bash
hub=http://127.0.0.1:17300
call() {
  printf 'Authorization: Bearer %s\n' "$(<collector.key)" | curl -fsS -H @- "$@"
}
```

### GET /v1/health

```bash
curl -fsS "$hub/v1/health"
```

No key needed. Expect HTTP 200 and `{"ok":true}` while the database file
is present and readable, 503 otherwise. This does not test writes: even a
full or read-only disk may pass.

### POST /v1/ingest

```bash
batch=$(jq -cn '((now*1000)|floor) as $t | {
  machine:"node-8",
  messages:[{provider:"claude",account:"blue",id:"reply-1",ts:$t,
             project:"orchard",session:"run-1",input:120,output:30}],
  readings:[{provider:"claude",account:"blue",source:"statusline",ts:$t,
             window:"weekly",percent:40,resetsAt:($t+302400000)}]}')
call --json "$batch" "$hub/v1/ingest"
```

On an empty hub expect `{"ok":true,"messages":1,"readings":1,"limits":0,"duplicates":0,"refused":0}`.
Resending the identical batch gives two duplicates. Check `refused` even on
200: malformed items can fail individually. Retry storage failures (503).
The body limit is 16 MiB. Numeric timestamps are Unix **milliseconds**.
Keys require `machine`; use stable response IDs and project keys, not local paths.
The hub also reads ProtoJSON: integers may be decimal strings (`"ts":"1790000000000"`),
and `resetsAt` and `retryAt` may be written `resets_at` and `retry_at`.

A message or limit may carry an `attribution`, which says
[which run it belongs to](allot-push.md#which-run-used-it). The hub accepts it
but doesn't store it, and it never makes a duplicate count as new.

`limits` holds the limits accounts hit on a plan that reports no percentages:
`{provider, account, ts}`, optionally `retryAt`,
`resetsAt` (when the plan resets, if the provider said), `session`, `model` and `code`.
They need only `usage:push`, carry no tokens and never count as usage. A
machine can only mark accounts it pushes usage for: a limit is `refused` unless
the same batch has a message of that account, or the hub already stores one
from that machine.

### GET /v1/pools

```bash
call "$hub/v1/pools" | jq '{recommended, freshForSeconds, pools}'
```

Each `provider-account` pool combines the latest reading of each window
across machines. Use `admin alias LOCAL FLEET` to unify account names,
`admin alias list` to inspect and `admin alias LOCAL --clear` to undo.
`percent` is used, capped at 100. `headroom` is the smallest remaining
percentage; `tightest` identifies that window (on a tie, an active window
comes first, then the `primary` one). Here `claude-blue` has 60% left and is
`recommended` (most headroom among fresh pools; `null` if none).
`admin pools --json` reads the snapshot locally.

`at` dates the snapshot or individual reading; `updatedAt` dates the newest
reading in a pool. `fresh` normally means `ageSeconds` is at most
`freshForSeconds` (21,600 by default; inspect with `admin fresh`, change
live with `admin fresh 3600`, restore with `admin fresh default`).
`stale` is its inverse. **An old pool also counts as fresh** if at least
one primary window has reset and every window has reset or is idle (zero
usage with no reset time). A passed `resetsAt` stays visible but usage
becomes 0%. `null` means no known reset, not a passed reset.

Each window has an ID (`window`), `label`, `shortLabel`, `primary`,
`remaining` (percent left), and `lengthSeconds`. `active` means a future
reset is known. For active windows of known length, `startedAt` is the
reset minus the duration, `pacePercent` is the percentage of time elapsed,
and `paceDelta` is usage minus elapsed percentage. Otherwise all three are
`null` and `paceStatus` is `idle`.

| `paceStatus` while running with known length | Usage relative to elapsed time |
| --- | --- |
| `critical` | Used up or more than 15 percentage points ahead |
| `over` | Otherwise more than 5 points ahead |
| `on` | Within 5 points |
| `under` | More than 5 points behind |

In the example half the week has elapsed, so `pacePercent` is about 50,
`paceDelta` about −10 points and `paceStatus` is `under`.

**ChatGPT accounts.** An `openai-chatgpt` sign-in reports no percentages, so
its pool shows what is known: two rolling windows (`openai-chatgpt.5h` and
`openai-chatgpt.7d`) with the `tokens` used, cache reads included. `headroom`,
`percent`, `remaining` and `resetsAt` are `null`: unknown, not empty or full.
It is never `recommended`. For other plans `tokens` is `null`. A
[token cap](#estimate-a-chatgpt-accounts-headroom) fills in all but `resetsAt` with an estimate.

When a request is refused for its limit, `limited` becomes `true`,
`limitedAt` says when, and `headroom` is 0. `retryAt` is always set
then: 5 hours after `limitedAt`, or the pushed limit's `retryAt` if that is
later. The provider's time is a hint for retrying the request, not the plan's
reset, so it can lengthen the hold but not shorten it. Only when the pushed
limit has a plan reset time (`resetsAt`, later than the limit itself) is
`retryAt` that time instead, sooner or later. OpenAI doesn't document one for
these limits, so expect the 5-hour hold most of the time. The limit clears at
`retryAt`, or at the account's first response after `limitedAt`, whichever
comes first. A later limit starts a new hold.
Every other plan has `limited: false`.

#### Estimate a ChatGPT account's headroom

To be warned before an account runs out, give it a token cap. See what it had
used at each limit it hit, then write the caps you choose in a HuJSON file (JSON
with comments and trailing commas):

```sh
admin calibrate work              # 5-hour and 7-day tokens at each limit; writes nothing
allot hub caps check caps.hujson
allot hub caps import caps.hujson # or show; used from the next request
```

```json
{"openai-chatgpt":[
  {"account":"work","windows":{"5h":2000000,"7d":30000000}}
]}
```

`account` is the fleet name, after aliases. Leave out a window to estimate
nothing for it; import `{"openai-chatgpt":[]}` to remove every cap. A window
with a cap has `estimated: true`, its `percent` is `tokens` over the cap (100 at
most), and `headroom`, `tightest` and `allot_hub_pool_headroom_percent` follow
from it, so an alert on low headroom also fires near the cap. While an account is `limited`
its headroom stays 0 whatever the estimate says.

**It is only an estimate**, from one account's past limits. OpenAI publishes no
such number and can change its limits; it may not count tokens as the hub does, cache
reads among them; usage the hub never sees isn't in it; and a limit can be
specific to one app, so it may say little about the others. When a limit was
hit, usually only one of the two windows had run out, and the hub can't tell
which: the other total is just what was used by then, too low for a cap. So an
estimate only warns. It is never `recommended`, and `/v1/budget` and
`/v1/select` hold an account by its real limit alone.

### GET /v1/status

```bash
call "$hub/v1/status?provider=claude&account=blue" | jq '{account, machines, weekly, projects}'
```

Use the fleet account name. Look for `node-8` and its `lastPush`, and
`orchard` in the projects. Responses without a known account are excluded.
Each `windows[].id` names a top-level state such as `weekly`, and a project's
use of that window under the same key. `windowReports`, and `windowUsage` in
each project, hold the same objects as maps by window ID. Report times
are UTC strings, not numeric timestamps. Status and budget return 404 for
unknown plans and 503 if budgets cannot be read. A ChatGPT account has no
windows here; its report carries its `pool`, as `/v1/pools` has it.

### GET /v1/budget

The hub holds the fleet's projects, by their keys, to budgets of its own, kept
in its database and used from the next request:

```sh
admin budget set orchard weekly=20 session=off   # a project's shares; WINDOW=off removes one
admin budget default weekly=5                 # every project without its own (default clear)
admin budget reserve weekly=10                # held back for reserve users (reserve clear)
admin budget reserve-user harvest on
admin budget show --json                      # clear PROJECT removes a project's budget
```

```bash
call "$hub/v1/budget?provider=claude&account=blue&project=orchard&priority=normal"
```

Read `allow`, not just HTTP status: a hold is also a 200. `reason` explains
the worst applicable `verdict`. Omit `project` to check only the reserve;
`group` restricts windows to a model family. Reserve users bypass the
reserve, not project limits.

| Fresh verdict | Priorities held |
| --- | --- |
| `ok` | none |
| `near` | `low` |
| `over` or `reserve` | `low`, `normal` (default) |

`high` and `critical` always pass. Stale or absent readings fail open even
on an adverse verdict. `resetsAt` is the latest known reset among windows
behind the worst verdict, or `null` for `ok` or no known reset.

A ChatGPT account has no budget to check, only its limit: while it is limited
**every** priority is held (`over`, with `resetsAt` its `retryAt`), and
otherwise all may start.

### POST /v1/select

```bash
call --json '{"project":"orchard","strategy":"drain_soonest_reset","candidates":[
  {"id":"first","allot":{"provider":"claude","account":"blue"}},
  {"id":"fallback","tier":"overflow","provider":"claude","account":"metered"}
]}' "$hub/v1/select" | jq '{allow, selected, resetsAt, ranked}'
```

Send at least one candidate (1 MiB body limit). `id` is yours; `provider`,
`account` and optional `group` go inline or under `allot` (takes precedence).
Each subscription (default tier) gets the budget check at the requested
`priority`. Here `first` wins if allowed; otherwise the unmetered `fallback`
wins. The response flattens candidate fields and normalizes tier `api` to
`overflow`.

1. `ranked` lists allowed fresh subscriptions, then allowed stale or unknown
   subscriptions (fail open), then overflow (treated as fresh), then held
   subscriptions by earliest release, unknown resets last.
2. Among fresh subscriptions, prefer those without a short window (up to
   six hours) at least 80% used or behind the adverse verdict. Then, if
   `avoid_cold_start` is true, defer candidates whose longest window starts
   on use and is inactive. These rules apply even to `sequential`.
3. `drain_soonest_reset` (default) prefers the earliest reset of the longest
   window, unknown last, then most headroom. `balance` prefers most headroom.
   `sequential` keeps input order. Input order breaks remaining ties.
   Only `drain_soonest_reset` defaults `avoid_cold_start` to true.

`selected` is the first allowed candidate. If all are held, `allow` is false,
`selected` is `null` and the top-level `resetsAt` gives the earliest known
release; otherwise that time is `null`. Ranked entries show individual
verdicts, headroom and windows. Unlike pools, selection windows return
`null` for past resets. A limited account is never selected.

### GET /metrics

```bash
call "$hub/metrics" | grep '^allot_hub_pool'
```

Both listeners return Prometheus text. Public aggregates cover requests
by route and status, accepted, duplicate and refused items, database health
and pool count. A caller who may read the pools (a valid hub key, or a
client certificate with `usage:read`) also gets
`allot_hub_pool_headroom_percent`, `allot_hub_pool_limited`,
`allot_hub_pool_age_seconds` and `allot_hub_pool_fresh`. A limited pool reports 0 headroom, so an alert on low
headroom fires on the hit; one with a token cap reports its estimate; one whose
headroom is unknown has no headroom sample. These identify accounts. Give Prometheus a separate key (`admin key add prometheus > prometheus.key` with `umask 077`) and install the file at the configured path:

```yaml
scrape_configs:
  - job_name: allot-hub
    scheme: https
    authorization:
      credentials_file: /etc/prometheus/allot-hub.key   # the alk_ key, alone
    static_configs:
      - targets: ["hub.example:17300"]
```

On the [certificate listener](#client-certificates) Prometheus needs no key.
Give it a client certificate and let its principal read, here `prometheus`
for the DNS SAN `prometheus.agents.example`:

```json
{"allot":[{"principals":["prometheus"],"capabilities":["usage:read"]}]}
```

A policy import replaces the whole policy, so add the rule to the one in use.

```yaml
scrape_configs:
  - job_name: allot-hub
    scheme: https
    tls_config:
      ca_file: /etc/prometheus/allot-hub/ca.crt        # signed the hub's certificate
      cert_file: /etc/prometheus/allot-hub/client.crt
      key_file: /etc/prometheus/allot-hub/client.key
    static_configs:
      - targets: ["hub.example:17301"]
```

Prometheus reads the certificate and key files again for new connections, so
a renewed certificate needs no restart.

A missing or invalid key (including an OIDC token), or a certificate the
policy doesn't let read, still gets aggregates. Disabled metrics return 404.
