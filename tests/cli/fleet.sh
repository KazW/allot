#!/usr/bin/env bash
# The fleet's view from a machine connected to a hub: the hub's status and
# accounts of a plan, and, once the hub can't be reached, its last answers,
# marked stale.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

db="$sandbox/hub.db"
pid=
stop_hub() { kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true; }
trap 'stop_hub; rm -rf "$sandbox"' EXIT

expect "no hub yet" "$(allot hub status --json | jq -c .)" '{"configured":false}'
if allot status --fleet --json >/dev/null 2>"$sandbox/err"; then fail "a fleet status without a hub"; fi
grep -q 'allot hub connect' "$sandbox/err" || fail "no hint to connect: $(cat "$sandbox/err")"

key="$(allot hub key add laptop --db "$db")"
# The binary itself, not the allot function, so $! is the hub and stopping it stops it.
"$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --db "$db" >"$sandbox/hub.out" 2>"$sandbox/hub.err" &
pid=$!
wait_for_hub "$pid" "$sandbox/hub.out" "$sandbox/hub.err"
url="$(grep -o 'http://[^ ]*' "$sandbox/hub.out")" || fail "no hub address: $(cat "$sandbox/hub.out")"

now=$(($(date +%s) * 1000))
later=$((now + 86400000))
batch="$(jq -nc --argjson now "$now" --argjson later "$later" '{machine: "vm-1",
  messages: [{provider: "claude", id: "c1", ts: $now, project: "shop", session: "v1", account: "team", input: 10, output: 20}],
  readings: [{provider: "claude", ts: $now, source: "statusline", window: "weekly", percent: 40, resetsAt: $later, account: "team"},
             {provider: "claude", ts: ($now - 1000), source: "statusline", window: "weekly", percent: 10, resetsAt: $later, account: "solo"},
             {provider: "other", ts: $now, source: "statusline", window: "weekly", percent: 5, resetsAt: $later, account: "x"}]}')"
code="$(curl -sS -o /dev/null -w '%{http_code}' -H "Authorization: Bearer $key" -H 'Content-Type: application/json' \
  --data "$batch" "$url/v1/ingest")"
expect "the push" "$code" 200

echo "$key" | allot hub connect "$url" >/dev/null
expect "connected" "$(allot hub status --json | jq -c '[.configured, .url]')" "[true,\"$url\"]"
if allot hub status --json | grep -c alk_ >/dev/null; then fail "hub status shows the key"; fi
allot hub status | grep -c "$url" >/dev/null || fail "hub status doesn't say which hub"

accounts="$(allot accounts --fleet --json)"
expect "the fleet's accounts of the provider" "$(jq -c '[.accounts[].id]' <<<"$accounts")" '["solo","team"]'
expect "fresh accounts" "$(jq -c '[.fleet, .stale, .active]' <<<"$accounts")" '[true,false,"solo"]'

status="$(allot status --fleet --account team --json)"
expect "the hub's status" "$(jq -c '[.account.id, .weekly.percent, (.projects[] | select(.path == "shop") | .weekly.tokens.output)]' <<<"$status")" '["team",40,20]'
expect "fresh status" "$(jq -c '[.fleet, .stale, has("staleReason")]' <<<"$status")" '[true,false,false]'
fetched="$(jq -r .fetchedAt <<<"$status")"
[[ $fetched == *Z ]] || fail "fetchedAt isn't UTC ISO 8601: $fetched"
expect "the first account when none is named" "$(allot status --fleet --json | jq -r .account.id)" solo
allot status --fleet --account team --all | grep -c "^Fleet:" >/dev/null || fail "the text doesn't say it's the fleet's"
expect "the cache folder is private" "$(stat -c %a "$ALLOT_STATE_DIR/fleet-cache")" 700
for f in "$ALLOT_STATE_DIR"/fleet-cache/*/; do expect "$f is private" "$(stat -c %a "$f")" 700; done
for f in "$ALLOT_STATE_DIR"/fleet-cache/*/*.json; do expect "$f is private" "$(stat -c %a "$f")" 600; done
if allot status --fleet --account nobody --json >/dev/null 2>&1; then fail "a status of an account the hub doesn't have"; fi

# The hub goes away: the last answers stand in, marked stale once it is asked.
fetched="$(allot status --fleet --fresh --account team --json | jq -r .fetchedAt)"
allot accounts --fleet --fresh --json >/dev/null
stop_hub
# An answer read moments ago is shown without asking the hub, so nothing notices yet.
expect "a status read moments ago" "$(allot status --fleet --account team --json | jq -c '[.account.id, .weekly.percent, .stale, .fetchedAt]')" \
  "[\"team\",40,false,\"$fetched\"]"
expect "accounts read moments ago" "$(allot accounts --fleet --json | jq -c '[.stale, [.accounts[].id]]')" '[false,["solo","team"]]'
# --fresh asks it, and finds it gone.
offline="$(allot status --fleet --fresh --account team --json)"
expect "the last status" "$(jq -c '[.account.id, .weekly.percent, .fleet, .stale]' <<<"$offline")" '["team",40,true,true]'
expect "when it was read" "$(jq -r .fetchedAt <<<"$offline")" "$fetched"
[[ -n $(jq -r .staleReason <<<"$offline") ]] || fail "no reason it is stale: $offline"
allot status --fleet --fresh --account team | grep -c "^Stale:" >/dev/null || fail "no stale banner offline"
expect "the last accounts" "$(allot accounts --fleet --fresh --json | jq -c '[.stale, [.accounts[].id]]')" '[true,["solo","team"]]'
if allot status --fleet --fresh --account never --json >/dev/null 2>&1; then fail "a status offline with nothing kept"; fi

# What one hub answered never stands in for another's, nor for another key's.
echo "$key" | allot hub connect http://127.0.0.1:1 >/dev/null
if allot status --fleet --fresh --account team --json >/dev/null 2>&1; then fail "another hub's status"; fi
if allot accounts --fleet --fresh --json >/dev/null 2>&1; then fail "another hub's accounts"; fi
echo "${key}x" | allot hub connect "$url" >/dev/null
if allot status --fleet --fresh --account team --json >/dev/null 2>&1; then fail "a status read with another key"; fi
echo "$key" | allot hub connect "$url" >/dev/null
expect "the first hub's last status again" "$(allot status --fleet --fresh --account team --json | jq -c '[.account.id, .stale]')" '["team",true]'

# The daemon reads the whole fleet on its tick, so what is shown next is at hand.
"$ALLOT_BIN" hub serve --listen "${url#http://}" --db "$db" >"$sandbox/hub.out" 2>"$sandbox/hub.err" &
pid=$!
wait_for_hub "$pid" "$sandbox/hub.out" "$sandbox/hub.err"
rm -r "$ALLOT_STATE_DIR/fleet-cache"
ALLOT_TICK_LIMIT=1 "$ALLOT_BIN" daemon 2>"$sandbox/daemon.err" || fail "the daemon failed: $(cat "$sandbox/daemon.err")"
stop_hub
for name in pools status-claude-solo status-claude-team; do
  compgen -G "$ALLOT_STATE_DIR/fleet-cache/*/$name.json" >/dev/null || fail "the daemon kept no $name: $(cat "$sandbox/daemon.err")"
done
expect "a status the daemon read" "$(allot status --fleet --account team --json | jq -c '[.account.id, .weekly.percent, .stale]')" '["team",40,false]'
expect "accounts the daemon read" "$(allot accounts --fleet --json | jq -c '[.stale, [.accounts[].id]]')" '[false,["solo","team"]]'
# With the hub gone, the daemon says so once, not on every tick.
ALLOT_TICK_MS=50 ALLOT_TICK_LIMIT=4 "$ALLOT_BIN" daemon 2>"$sandbox/daemon.err" || fail "the daemon failed offline: $(cat "$sandbox/daemon.err")"
expect "one line on the fleet" "$(grep -c '^allot daemon: fleet: ' "$sandbox/daemon.err")" 1

# Without --fleet, nothing changes.
expect "the local accounts" "$(allot accounts --json | jq 'has("fleet")')" false
