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
wait_for_hub "$pid" "$sandbox/out" "$sandbox/err"
url="$(grep -o 'http://[^ ]*' "$sandbox/out")" || fail "no hub address: $(cat "$sandbox/out")"

call() { curl -sS -o "$sandbox/body" -w '%{http_code}' "$@"; }
# Without --tls-cert it speaks plain HTTP, for a proxy in front to terminate TLS.
[[ $url == http://* ]] || fail "not plain HTTP: $url"
expect "no TLS without a certificate" "$(curl -sk -o /dev/null -w '%{http_code}' "https://${url#http://}/v1/health" || true)" 000
if hub serve --listen 127.0.0.1:0 --tls-cert "$sandbox/none.crt" 2>/dev/null; then fail "started with a certificate and no key"; fi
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
expect "a resend stores nothing new" "$(jq -c '[.messages, .readings, .duplicates, .refused, .ok]' "$sandbox/body")" "[0,0,4,1,true]"
# The same machine reads its second account in the same millisecond: both are kept.
other="$(jq -nc --argjson now "$now" --argjson later "$later" '{machine: "laptop",
  readings: [{provider: "p", ts: $now, source: "statusline", window: "weekly", percent: 95, resetsAt: $later, account: "work"}]}')"
expect "the other account's reading at once" "$(send "$other")" 200
expect "it is stored" "$(jq -c '[.readings, .duplicates]' "$sandbox/body")" "[1,0]"
expect "a push without a machine is refused" "$(send '{"messages": []}')" 400
expect "a body that isn't JSON is refused" "$(send 'nope')" 400

# --- pools: the tightest window decides; aliases rename accounts ---
expect "pools" "$(call -H "Authorization: Bearer $key" "$url/v1/pools")" 200
expect "pool ids" "$(jq -c '[.pools[].id]' "$sandbox/body")" '["p-main","p-work"]'
expect "headroom is the tightest window's" "$(jq -r '.pools[] | select(.id == "p-main") | "\(.headroom) \(.tightest)"' "$sandbox/body")" "30 session"
expect "both accounts read at once are pooled" "$(jq -c '[.pools[] | [.id, .headroom]]' "$sandbox/body")" '[["p-main",30],["p-work",5]]'
expect "the most headroom is recommended" "$(jq -r .recommended "$sandbox/body")" p-main
expect "age and staleness" "$(jq -c '[.pools[0] | (.ageSeconds < 60), .stale, .fresh]' "$sandbox/body")" "[true,false,true]"
expect "the default freshness" "$(jq -r .freshForSeconds "$sandbox/body")" 21600
hub alias main personal >/dev/null
expect "renamed" "$(hub pools --json | jq -c '[.pools[].id]')" '["p-personal","p-work"]'
hub pools | grep -c '^\* p-personal' >/dev/null || fail "the text list doesn't mark the recommended pool: $(hub pools)"
# A pool of two windows lists each under it, the untightest too.
hub pools | grep -cE '^    weekly +60\.0% left$' >/dev/null || fail "the text list doesn't show each window: $(hub pools)"
hub pools | grep -cE '^    session +30\.0% left$' >/dev/null || fail "the text list doesn't show the tightest window: $(hub pools)"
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
jq -r .error "$sandbox/body" | grep -c 'there are: personal' >/dev/null || fail "doesn't list the accounts: $(cat "$sandbox/body")"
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

# --- the hub's budgets, and the dispatch check over them ---
expect "no budgets yet" "$(hub budget show)" "No project budgets."
expect "a budget" "$(hub budget set shop weekly=1 session=50 --json | jq -c .projects.shop)" '{"session":50,"weekly":1}'
if hub budget set shop nope=5 2>/dev/null; then fail "set a window no provider has"; fi
if hub budget set shop weekly=150 2>/dev/null; then fail "set a share over 100"; fi
if hub budget set shop weekly=-5 2>/dev/null; then fail "set a negative share"; fi
if hub budget set shop weekly=nan 2>/dev/null; then fail "set a share that is no number"; fi
if hub budget set shop 2>/dev/null; then fail "set a budget of nothing"; fi
if hub budget reserve weekly=100 2>/dev/null; then fail "held back the whole plan"; fi
expect "a window's share removed" "$(hub budget set shop session=off --json | jq -c .projects.shop)" '{"weekly":1}'
expect "the default" "$(hub budget default weekly=50 --json | jq -c .default)" '{"weekly":50}'
expect "the reserve" "$(hub budget reserve weekly=70 --json | jq -c .reserve)" '{"weekly":70}'
expect "a reserve user" "$(hub budget reserve-user shop on --json | jq -c .reserveUsers)" '["shop"]'
hub budget show | grep -c '^reserve users  shop$' >/dev/null || fail "the text doesn't list the reserve users: $(hub budget show)"
budget() { call -H "Authorization: Bearer $key" "$url/v1/budget$1"; }
expect "the check needs a key" "$(call "$url/v1/budget?provider=claude&account=main")" 401
expect "the check names its plan" "$(budget "?provider=claude")" 400
expect "a priority it knows" "$(budget "?provider=claude&account=main&priority=urgent")" 400
expect "no such account" "$(budget "?provider=claude&account=nobody")" 404
expect "no such provider" "$(budget "?provider=nope&account=main")" 404
expect "over its own budget" "$(budget "?provider=claude&account=main&project=shop")" 200
expect "normal work waits" "$(jq -c '[.project, .verdict, .allow, .fresh, .stale, .priority, (.resetsAt > 0)]' "$sandbox/body")" \
  '["shop","over",false,true,false,"normal",true]'
expect "high may start" "$(budget "?provider=claude&account=main&project=shop&priority=high" >/dev/null; jq -r .allow "$sandbox/body")" true
expect "the reserve holds every other project" "$(budget "?provider=claude&account=main&project=blog" >/dev/null; jq -c '[.verdict, .allow]' "$sandbox/body")" '["reserve",false]'
expect "and work of no project" "$(budget "?provider=claude&account=main&priority=low" >/dev/null; jq -c '[.project, .verdict, .allow]' "$sandbox/body")" '["","reserve",false]'
hub budget reserve clear >/dev/null
expect "within the default" "$(budget "?provider=claude&account=main&project=blog&priority=low" >/dev/null; jq -c '[.verdict, .allow, .resetsAt, .reason]' "$sandbox/body")" \
  '["ok",true,null,"within budget; low priority may start"]'

# --- the selection among accounts, by the same check ---
choose() { call -H "Authorization: Bearer $key" -H 'Content-Type: application/json' --data "$1" "$url/v1/select"; }
candidates='[{"id": "w", "allot": {"provider": "claude", "account": "work"}},
  {"id": "m", "profile": "opus", "allot": {"provider": "claude", "account": "main", "group": ""}},
  {"id": "api", "tier": "api", "allot": {"provider": "anthropic-api", "account": "default"}}]'
expect "the selection needs a key" "$(call --data '{}' "$url/v1/select")" 401
expect "candidates, at least one" "$(choose '{"candidates": []}')" 400
expect "a strategy it knows" "$(choose "{\"strategy\": \"random\", \"candidates\": $candidates}")" 400
expect "the fresh account within budget" "$(choose "{\"project\": \"blog\", \"candidates\": $candidates}")" 200
expect "goes first" "$(jq -c '[.allow, .selected.id, .selected.tier, .verdict, .fresh, .resetsAt, [.ranked[].id]]' "$sandbox/body")" \
  '[true,"m","subscription","ok",true,null,["m","w","api"]]'
expect "its windows" "$(jq -c '.ranked[0] | [.headroom, (.windows[] | [.window, .percent, .active])]' "$sandbox/body")" \
  '[60,["weekly",40,true],["session",0,false]]'
expect "unread and overflow" "$(jq -c '[.ranked[1] | .stale, .headroom], [.ranked[2] | .tier, .allow, .headroom]' "$sandbox/body")" \
  '[true,null]
["overflow",true,null]'
expect "over budget on the fresh one" "$(choose "{\"project\": \"shop\", \"candidates\": $candidates}")" 200
expect "the unread account fails open" "$(jq -c '[.selected.id, .stale, [.ranked[] | [.id, .allow]]]' "$sandbox/body")" \
  '["w",true,[["w",true],["api",true],["m",false]]]'
expect "nothing may start" "$(choose '{"project": "shop", "candidates": [{"id": "m", "provider": "claude", "account": "main"}]}')" 200
expect "and when it may" "$(jq -c '[.allow, .selected, .verdict, (.resetsAt > 0)]' "$sandbox/body")" '[false,null,"over",true]'
hub budget clear shop >/dev/null
hub budget default clear >/dev/null
expect "all cleared but the mark" "$(hub budget reserve-user shop off --json | jq -c .)" '{"projects":{}}'

# --- metrics: Prometheus text on the key listener; the totals with no key, each pool's with one ---
expect "metrics need no key" "$(call -D "$sandbox/headers" "$url/metrics")" 200
grep -qi '^content-type: text/plain; version=0.0.4' "$sandbox/headers" || fail "not Prometheus text: $(cat "$sandbox/headers")"
call "$url/nothing/here" >/dev/null || true
call "$url/metrics" >/dev/null
metric() { grep -Fx "$1" "$sandbox/body" >/dev/null || fail "no '$1' in: $(cat "$sandbox/body")"; }
metric 'allot_hub_requests_total{route="/v1/ingest",status="200"} 6'
metric 'allot_hub_requests_total{route="/v1/ingest",status="400"} 2'
metric 'allot_hub_requests_total{route="/v1/pools",status="401"} 3'
metric 'allot_hub_requests_total{route="other",status="404"} 1'
metric 'allot_hub_requests_total{route="/v1/budget",status="200"} 5'
metric 'allot_hub_requests_total{route="/v1/budget",status="400"} 2'
metric 'allot_hub_requests_total{route="/v1/select",status="200"} 3'
metric 'allot_hub_requests_total{route="/v1/select",status="400"} 2'
# The resend's response was already there: it isn't counted again.
metric 'allot_hub_ingested_messages_total 6'
metric 'allot_hub_duplicate_items_total 4'
metric 'allot_hub_database_up 1'
metric 'allot_hub_pools 4'
# Each pool's series name its account: only for a caller who may read /v1/pools.
if grep -q '^allot_hub_pool_' "$sandbox/body"; then fail "pool series without a key: $(cat "$sandbox/body")"; fi
expect "metrics with a revoked key" "$(call -H "Authorization: Bearer $spare" "$url/metrics")" 200
if grep -q '^allot_hub_pool_' "$sandbox/body"; then fail "pool series for a revoked key"; fi
expect "metrics with a key" "$(call -H "Authorization: Bearer $key" "$url/metrics")" 200
metric 'allot_hub_pools 4'
metric 'allot_hub_pool_headroom_percent{pool="p-main",provider="p",account="main"} 30'
grep -q '^allot_hub_pool_age_seconds{pool="p-main"} [0-9.]*$' "$sandbox/body" || fail "no age: $(cat "$sandbox/body")"
"$ALLOT_BIN" hub serve --listen 0.0.0.0:0 --no-metrics --db "$db" >"$sandbox/quiet" 2>&1 &
quiet=$!
trap 'kill -TERM "$pid" "$quiet" 2>/dev/null; wait 2>/dev/null || true; rm -rf "$sandbox"' EXIT
wait_for_hub "$quiet" "$sandbox/quiet" "$sandbox/quiet" listening "the second hub"
port="$(grep -o 'http://[^ ]*' "$sandbox/quiet" | sed 's/.*://')" || fail "no hub address: $(cat "$sandbox/quiet")"
expect "listening on every address" "$(call "http://127.0.0.1:$port/v1/health")" 200
expect "no metrics when turned off" "$(call "http://127.0.0.1:$port/metrics")" 404
kill -TERM "$quiet" && wait "$quiet" 2>/dev/null || true
trap 'kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true; rm -rf "$sandbox"' EXIT

# --- backup: a copy made while the hub runs, which a hub can open; the database stays in WAL mode ---
if hub backup 2>/dev/null; then fail "backed up to nowhere"; fi
for self in "$db" "$db-wal" "$db-shm" "$sandbox/./hub.db"; do
  if hub backup "$self" 2>"$sandbox/err"; then fail "backed up over the database: $self"; fi
  grep -q "is the hub's database" "$sandbox/err" || fail "no reason for $self: $(cat "$sandbox/err")"
done
if allot hub backup "$sandbox/typo.copy" --db "$sandbox/typo.db" 2>"$sandbox/err"; then fail "backed up a database that isn't there"; fi
grep -q "no hub database" "$sandbox/err" || fail "no reason: $(cat "$sandbox/err")"
[[ ! -e $sandbox/typo.db && ! -e $sandbox/typo.copy ]] || fail "made a database to back up"
expect "backed up" "$(hub backup "$sandbox/copy.db" --json | jq -r .ok)" true
send "$push" >/dev/null
expect "a newer backup replaces it" "$(hub backup "$sandbox/copy.db")" "Backed up to $sandbox/copy.db"
[[ ! -e $sandbox/copy.db.partial ]] || fail "a partial copy was left behind"
if compgen -G "$sandbox/.allot-backup-*" >/dev/null; then fail "the backup's directory was left behind"; fi
expect "the copy's keys" "$(allot hub key list --json --db "$sandbox/copy.db" | jq -c '[.keys[].name]')" '["laptop","spare"]'
expect "the copy's pools" "$(allot hub pools --json --db "$sandbox/copy.db" | jq -c '[.pools[].id]')" "$(hub pools --json | jq -c '[.pools[].id]')"
expect "still WAL" "$(od -An -tu1 -j18 -N2 "$db" | tr -s ' ')" " 2 2"
