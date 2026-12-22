// Written by `mise run embed-skills` from skills/*.md: edit those, not this.
#include "headless/skills.h"

#include <array>
#include <string_view>
#include <vector>

namespace {
constexpr std::array<std::string_view, 1> Texts{
    R"SKILL(---
name: allot-agent-quickstart
description: Read an allot hub from Bash with the headless allot, to see what is left of each account's plan and whether work may start.
---

# allot for agents

allot measures how much of an AI coding plan is used. A hub adds up every
machine's usage; the headless `allot` reads that hub and nothing else. It keeps
nothing and changes nothing. Use `--json` when you parse its output.

## 1. Set it up

Everything comes from the environment, and is often set already: try
`allot hub status` first. Keys and certificates are files, named by their paths.
Never print a key, and never put one on a command line.

| Variable | Meaning |
|---|---|
| `ALLOT_HUB_URL` | The hub: `https://...`, or `http://127.0.0.1:PORT`. Required |
| `ALLOT_TOKEN_FILE` | A file holding an `alk_` key. When it is set, the client certificate isn't used |
| `ALLOT_CLIENT_CERT`, `ALLOT_CLIENT_KEY` | A client certificate and its key (PEM). Default: `ADJUTANT_TLS_CERT`, `ADJUTANT_TLS_KEY` |
| `ALLOT_CA_CERT` | The authorities to trust. Default: `ADJUTANT_TLS_CA`, else the system's |
| `ALLOT_PROVIDER` | The provider when `--provider` isn't given. Without either, `allot --help` names the default; when the hub has no pool of it, the hub's first is used |
| `ALLOT_ACCOUNT` | The account when `--account` isn't given. Default: the hub's first of the provider |

A key may do everything. A client certificate may do what the hub's policy gives
it: reading needs `usage:read`.

## 2. Commands

```bash
allot hub status                 # the hub's address, and whether it answers
allot hub pools                  # every account's pool, and what is left of it
allot accounts                   # the accounts of one provider
allot status                     # how much of one account's plan is used
allot status --all               # and each project's share of it
allot status --account ID --provider ID --json
```

`allot hub status` doesn't prove that you may read: a key the hub refuses shows
only in the other commands.

| Exit code | Meaning |
|---|---|
| 0 | Done |
| 1 | The hub can't be reached, refused, or has no such account |
| 2 | Not set up, or a command, option or skill it doesn't have |

Errors go to stderr. With `--json` there is also `{"ok": false, "error": "..."}`
on stdout, except that `hub status` answers in its own shape:

| Command | `--json` prints |
|---|---|
| `hub status` | `{"configured": true, "url", "reachable"}`, and `"error"` when the hub doesn't answer |
| `hub pools` | `{"at", "freshForSeconds", "recommended", "pools": [...]}` |
| `accounts` | `{"accounts": [{"id", "active", ...}], "active", "fetchedAt", ...}` |
| `status` | `{"provider", "account": {"id", ...}, "windows": [{"id", "label", "primary", ...}], "projects": [...], ...}`, and one object for each window under its id, with `percent` and `resetsAt` |

## 3. Read the headroom

A pool is one account of one provider; its `id` is `PROVIDER-ACCOUNT`. A plan has
several limit windows (a short one and a long one, say), each in the pool's
`windows`.

- `headroom` is the percent **left** on the window with the least left, which
  `tightest` names. `allot hub pools` prints it as "left".
- `percent` is the percent **used** of a window, and `remaining` what is left.
  `allot status` prints the percent used, or a dash when it isn't known.
- `recommended` is the id of the fresh pool with the most headroom (`*` in the
  text), or `null` when no pool is fresh.
- `paceStatus` compares a window's use with the time gone in it: `under`, `on`,
  `over`, `critical` (far ahead, or used up), or `idle`.
- Times in `hub pools` are milliseconds since 1970; those in `status` are ISO 8601
  text, empty when unknown.

**Idle windows.** `"active": false` means the window isn't running. `resetsAt` is
then `null` (no reset is known, as before its first use) or a time that has
passed, which counts as 0% used. Neither is an error: don't wait for a reset.

**Stale pools.** `"stale": true` (`stale` in the text) means that the newest
reading is older than `freshForSeconds`, so the headroom may be out of date. Treat
it as unknown, neither full nor empty; `ageSeconds` says how old it is. The
`stale` in `status` is about the hub's answer, not its readings: look at the
window's `lastReadingAt` there.

**Unknown headroom.** A ChatGPT account reports no percentages: its `headroom` is
`null` (`–` in the text) and its windows have only the `tokens` used. With
`"estimated": true` on a window, its percent is a guess from a token cap set on
the hub: a warning that the account may run out soon, not a measured value. `"limited":
true` means it hit its limit: its headroom is 0 and nothing may start there until
`retryAt`, or until it answers again if that is sooner.

**Check once.** Read the hub before you start a large piece of work, act on the
answer, and carry on. Don't poll it in a loop: the readings arrive only now and
then. When nothing is left, report the window's `resetsAt` and stop.

## 4. Ask whether work may start

This is for a dispatcher. The headless `allot` has no command for it; ask the
hub's HTTP API. Both requests only read, and need a key or, with a client
certificate, `usage:read`.

This function sends the key from its file, so that it is on no command line. Like
`allot`, it refuses plain `http` to any other machine, where the key could be
read on the way. `-q` keeps a `.curlrc` from turning off the certificate check or
logging the key:

```bash
ask_hub() {  # ask_hub PATH [curl options]
  local url="${ALLOT_HUB_URL%/}$1" ca="${ALLOT_CA_CERT:-${ADJUTANT_TLS_CA:-}}"
  local options=(-q -sS --fail-with-body --max-time 10)
  shift
  if [[ ! $url =~ ^(https://|http://127\.0\.0\.1:[0-9]+/) ]]; then
    echo "ALLOT_HUB_URL must start with https://" >&2
    return 2
  fi
  if [[ $url == http:* ]]; then options+=(--noproxy 127.0.0.1); fi
  if [[ -n $ca ]]; then options+=(--cacert "$ca"); fi
  if [[ -n ${ALLOT_TOKEN_FILE:-} ]]; then
    curl "${options[@]}" -H @<(printf 'Authorization: Bearer %s\n' "$(<"$ALLOT_TOKEN_FILE")") "$@" "$url"
  else
    curl "${options[@]}" --cert "${ALLOT_CLIENT_CERT:-${ADJUTANT_TLS_CERT:-}}" \
      --key "${ALLOT_CLIENT_KEY:-${ADJUTANT_TLS_KEY:-}}" "$@" "$url"
  fi
}
```

`GET /v1/budget` says whether work for a project may start on one account.
`project`, `priority` (`low`, `normal`, `high` or `critical`; default `normal`)
and `group` (a model family, to count only its windows) may be left out. The
provider and account are a pool's, from `allot hub pools --json`:

```bash
provider="${ALLOT_PROVIDER:?name a provider}" account="${ALLOT_ACCOUNT:?name an account}"
ask_hub /v1/budget --get --data-urlencode "provider=$provider" --data-urlencode "account=$account" \
  --data-urlencode "project=shop" --data-urlencode "priority=normal"
```

`allow` is the answer and `reason` explains it. `verdict` is `ok`, `near`, `over`
or `reserve`, and `resetsAt` (milliseconds, or `null`) is when a verdict other than
`ok` ends. With `stale` readings everything is allowed.

`POST /v1/select` picks one of several accounts:

```bash
ask_hub /v1/select -H 'Content-Type: application/json' --data @- <<JSON
{"project": "shop", "priority": "normal", "strategy": "balance",
 "candidates": [{"id": "first", "provider": "$provider", "account": "$account"},
                {"id": "unmetered", "tier": "overflow", "provider": "$provider", "account": "paid-api"}]}
JSON
```

`strategy` is `drain_soonest_reset` (the default), `balance` (the most headroom)
or `sequential` (your order). An `overflow` candidate is taken only when no
`subscription` (the default `tier`) may start, and **its own budget isn't
checked**: use it only for an account that is meant to be unmetered, such as a
paid API. A spare account with a plan is a `subscription` too. The answer has `allow`, the
`selected` candidate (`null` when none may start; `resetsAt` is then the first
reset that lets one, when known), `reason`, and every candidate in `ranked`.

An error is `{"ok": false, "error": "..."}` with the HTTP status: 400 (a bad
request), 401 (no valid key or certificate), 403 (the policy doesn't allow it),
404 (`/v1/budget`: no such provider or account) or 503 (the hub can't read its
budgets).
)SKILL",
};
}  // namespace

namespace Headless {
std::vector<std::string_view> skillTexts() { return {Texts.begin(), Texts.end()}; }
}
