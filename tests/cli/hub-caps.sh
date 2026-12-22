#!/usr/bin/env bash
# A ChatGPT account's headroom estimated from a token cap: the caps file, the
# suggestions of `allot hub calibrate`, and what the hub answers with them.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

db="$sandbox/hub.db"
hub() { allot hub "$@" --db "$db"; }

# Calibrating writes nothing, not even an empty database.
if hub calibrate demo 2>/dev/null; then fail "calibrated without a database"; fi
[[ ! -e $db ]] || fail "calibrating made a database"

key="$(hub key add vm)"
"$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --db "$db" >"$sandbox/out" 2>"$sandbox/err" &
pid=$!
trap 'kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true; rm -rf "$sandbox"' EXIT
wait_for_hub "$pid" "$sandbox/out" "$sandbox/err"
url="$(grep -o 'http://[^ ]*' "$sandbox/out")" || fail "no hub address: $(cat "$sandbox/out")"
get() { curl -fsS -H "Authorization: Bearer $key" "$url$1"; }

now="$(date +%s%3N)"
hit=$((now - 86400000))
jq -nc --argjson now "$now" --argjson hit "$hit" '{machine: "vm",
  messages: ([{id: "a", ts: ($hit - 1000), input: 800}, {id: "b", ts: ($hit - 21600000), input: 1200},
              {id: "c", ts: $now, input: 600}]
             | map(. + {provider: "openai-chatgpt", account: "demo", project: "shop"})),
  limits: [{provider: "openai-chatgpt", account: "demo", ts: $hit, code: "usage_limit_reached"}]}' >"$sandbox/push"
curl -fsS -H "Authorization: Bearer $key" --json @"$sandbox/push" "$url/v1/ingest" >/dev/null

# --- calibrate: the totals before each limit, and nothing changed ---
expect "the totals at the limit" "$(hub calibrate demo --json | jq -c '[.provider, .account, .limits]')" \
  "[\"openai-chatgpt\",\"demo\",[{\"at\":$hit,\"windows\":{\"5h\":800,\"7d\":2000}}]]"
hub calibrate demo | grep -c '  5h 800  7d 2000$' >/dev/null || fail "no totals in the text: $(hub calibrate demo)"
hub calibrate demo | grep -ci 'estimate' >/dev/null || fail "the text doesn't say it's an estimate"
if hub calibrate nobody 2>/dev/null; then fail "calibrated an account the hub doesn't know"; fi
expect "no cap set by it" "$(hub caps show)" ""
expect "no cap, no estimate" "$(get /v1/pools | jq -c '.pools[0] | [.headroom, .tightest, .windows[].estimated]')" '[null,"",false,false]'

# --- the caps: checked, kept as written, used by the running hub at once ---
cat >"$sandbox/caps.hujson" <<'CAPS'
{
  // From allot hub calibrate demo.
  "openai-chatgpt": [
    {"account": "demo", "windows": {"5h": 800, "7d": 10000}},
  ],
}
CAPS
echo '{"openai-chatgpt": [{"account": "demo", "windows": {"6h": 1}}]}' >"$sandbox/wrong.hujson"
if hub caps import "$sandbox/wrong.hujson" 2>"$sandbox/err"; then fail "imported a window there isn't"; fi
grep -q 'no window "6h"' "$sandbox/err" || fail "no reason: $(cat "$sandbox/err")"
expect "a check" "$(hub caps check "$sandbox/caps.hujson" --json | jq -c .)" '{"accounts":1,"ok":true}'
expect "stores nothing" "$(hub caps show)" ""
hub caps import "$sandbox/caps.hujson" >/dev/null
expect "kept as written" "$(hub caps show)" "$(cat "$sandbox/caps.hujson")"
expect "the estimate" "$(get /v1/pools | jq -c '.pools[0] | [.headroom, .tightest, .limited, (.windows[] | .percent, .estimated)]')" \
  '[25,"openai-chatgpt.5h",false,75,true,26,true]'
expect "not recommended" "$(get /v1/pools | jq -c .recommended)" null
get /metrics | grep -c '^allot_hub_pool_headroom_percent{.*account="demo"} 25$' >/dev/null || fail "no estimate in the metrics"
hub pools | grep -c '25\.0% left (openai-chatgpt\.5h, estimated)$' >/dev/null || fail "the text doesn't say it's estimated: $(hub pools)"
hub pools | grep -c '600 tokens, about 25\.0% left$' >/dev/null || fail "the text has no estimate for the window: $(hub pools)"

# --- a limit is 0, whatever the estimate says ---
jq -c --argjson at "$((now + 1))" '.messages = [] | .limits[0].ts = $at' "$sandbox/push" >"$sandbox/limit"
curl -fsS -H "Authorization: Bearer $key" --json @"$sandbox/limit" "$url/v1/ingest" >/dev/null
expect "limited" "$(get /v1/pools | jq -c '.pools[0] | [.headroom, .limited]')" '[0,true]'

echo '{"openai-chatgpt": []}' >"$sandbox/none.hujson"
hub caps import "$sandbox/none.hujson" >/dev/null
expect "no caps again" "$(get /v1/pools | jq -c '[.pools[0].windows[].percent]')" '[null,null]'
