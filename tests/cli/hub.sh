#!/usr/bin/env bash
# The hub: keys (kept as hashes), a machine's push taken once however often it
# is sent, and the pools it adds up, over HTTP and on the command line.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

db="$sandbox/hub.db"
hub() { allot hub "$@" --db "$db"; }

# --- keys: shown once, stored only as a hash, revocable ---
key="$(hub key add laptop)"
[[ $key == alk_* && ${#key} -eq 47 ]] || fail "not a key: $key"
if hub key add laptop 2>/dev/null; then fail "added a second key with the same name"; fi
expect "listed" "$(hub key list --json | jq -r '.keys[].name')" laptop
if grep -qa "$key" "$db"*; then fail "the key itself is in the database"; fi
spare="$(hub key add spare)"
hub key revoke spare >/dev/null
expect "revoked" "$(hub key list --json | jq -r '.keys[] | select(.name == "spare") | .revoked > 0')" true

# --- the server ---
# The binary itself, not the hub function, so $! is the hub and stopping it stops it.
"$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --db "$db" >"$sandbox/out" 2>"$sandbox/err" &
pid=$!
trap 'kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true; rm -rf "$sandbox"' EXIT
for _ in $(seq 50); do grep -q listening "$sandbox/out" && break; sleep 0.1; done
url="$(grep -o 'http://[^ ]*' "$sandbox/out")" || fail "the hub didn't start: $(cat "$sandbox/err")"

call() { curl -sS -o "$sandbox/body" -w '%{http_code}' "$@"; }
expect "health needs no key" "$(call "$url/v1/health")" 200
expect "health" "$(jq -r .ok "$sandbox/body")" true
expect "pools need a key" "$(call "$url/v1/pools")" 401
expect "a revoked key is refused" "$(call -H "Authorization: Bearer $spare" "$url/v1/pools")" 401
expect "a made-up key is refused" "$(call -H "Authorization: Bearer alk_nope" "$url/v1/pools")" 401

now=$(($(date +%s) * 1000))
later=$((now + 86400000))
push="$(jq -nc --argjson now "$now" --argjson later "$later" '{machine: "laptop",
  messages: [{provider: "p", id: "msg_1", ts: $now, project: "allot", session: "s1", account: "main", input: 10, output: 20},
             {provider: "p", id: "", ts: $now, project: "allot"}],
  readings: [{provider: "p", ts: $now, source: "statusline", window: "weekly", percent: 40, resetsAt: $later, account: "main"},
             {provider: "p", ts: $now, source: "statusline", window: "session", percent: 70, resetsAt: $later, account: "main"},
             {provider: "p", ts: ($now - 1000), source: "statusline", window: "weekly", percent: 90, resetsAt: $later, account: "work"}]}')"
send() { call -H "Authorization: Bearer $key" -H 'Content-Type: application/json' --data "$1" "$url/v1/ingest"; }
expect "push taken" "$(send "$push")" 200
expect "counts" "$(jq -c '[.messages, .readings, .refused]' "$sandbox/body")" "[1,3,1]"
expect "a resend is taken again" "$(send "$push")" 200
expect "a push without a machine is refused" "$(send '{"messages": []}')" 400
expect "a body that isn't JSON is refused" "$(send 'nope')" 400

# --- pools: the tightest window decides; aliases rename accounts ---
expect "pools" "$(call -H "Authorization: Bearer $key" "$url/v1/pools")" 200
expect "pool ids" "$(jq -c '[.pools[].id]' "$sandbox/body")" '["p-main","p-work"]'
expect "headroom is the tightest window's" "$(jq -r '.pools[] | select(.id == "p-main") | "\(.headroom) \(.tightest)"' "$sandbox/body")" "30 session"
expect "the most headroom is recommended" "$(jq -r .recommended "$sandbox/body")" p-main
expect "age and staleness" "$(jq -c '[.pools[0] | (.ageSeconds < 60), .stale, .fresh]' "$sandbox/body")" "[true,false,true]"
expect "the default freshness" "$(jq -r .freshForSeconds "$sandbox/body")" 21600
hub alias main personal >/dev/null
expect "renamed" "$(hub pools --json | jq -c '[.pools[].id]')" '["p-personal","p-work"]'
hub pools | grep -q '^\* p-personal' || fail "the text list doesn't mark the recommended pool: $(hub pools)"
hub alias main --clear >/dev/null
# Freshness lives in the database and changes while the hub runs: with none
# fresh, nothing is recommended (null, so a dispatcher can tell).
expect "freshness set" "$(hub fresh 0 --json | jq -r .freshForSeconds)" 21600
hub fresh default >/dev/null
sleep 1.1
hub fresh 1 >/dev/null
expect "nothing fresh" "$(call -H "Authorization: Bearer $key" "$url/v1/pools" >/dev/null; jq -c '[.recommended, .pools[0].stale]' "$sandbox/body")" "[null,true]"
hub fresh default >/dev/null

# --- status: an account's report over every machine ---
week="$(jq -nc --argjson now "$now" --argjson later "$later" '{machine: "laptop",
  messages: [{provider: "claude", id: "c1", ts: $now, project: "shop", session: "l1", account: "main", input: 10, output: 20}],
  readings: [{provider: "claude", ts: $now, source: "statusline", window: "weekly", percent: 40, resetsAt: $later, account: "main"}]}')"
expect "the laptop's push" "$(send "$week")" 200
vm="$(jq -c '.machine = "vm-1" | .messages[0] += {id: "c2", session: "v1", account: "personal"} | .readings[0] += {percent: 42, account: "personal"}' <<<"$week")"
expect "a machine's push, read in the same millisecond" "$(send "$vm")" 200
hub alias main personal >/dev/null
status() { call -H "Authorization: Bearer $key" "$url/v1/status$1"; }
expect "status needs a key" "$(call "$url/v1/status?provider=claude&account=personal")" 401
expect "status names its plan" "$(status "?provider=claude")" 400
expect "no such account" "$(status "?provider=claude&account=main")" 404
jq -r .error "$sandbox/body" | grep -q 'there are: personal' || fail "doesn't list the accounts: $(cat "$sandbox/body")"
expect "no such provider" "$(status "?provider=nope&account=personal")" 404
expect "status" "$(status "?provider=claude&account=personal")" 200
expect "both machines add up" "$(jq -c '[.account.id, .weekly.percent, (.projects[] | select(.path == "shop") | .weekly.tokens.output)]' "$sandbox/body")" '["personal",42,40]'
expect "the machines" "$(jq -c '[.machines[].name]' "$sandbox/body")" '["laptop","vm-1"]'
hub alias main --clear >/dev/null
expect "rename removed" "$(hub alias list --json | jq -c .aliases)" "{}"

# --- a session that goes to another account and back counts under each for its own ---
swap="$(jq -nc --argjson now "$now" '{machine: "laptop", messages: [
  {id: "x1", ts: ($now - 3000), account: "main", output: 1}, {id: "x2", ts: ($now - 2000), account: "work", output: 2},
  {id: "x3", ts: ($now - 1000), account: "main", output: 4}] | map(. + {provider: "claude", project: "swap", session: "x"})}')"
expect "the switching session's push" "$(send "$swap")" 200
swapped() { status "?provider=claude&account=$1" >/dev/null; jq -c '.projects[] | select(.path == "swap") | .weekly.tokens.output' "$sandbox/body"; }
expect "before and after the switch" "$(swapped main)" 5
expect "during the switch" "$(swapped work)" 2
