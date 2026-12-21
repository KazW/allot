#!/usr/bin/env bash
# A machine pushes what it recorded to the hub: named by project keys, never
# by its paths; once, however often it pushes; and, when the hub is down,
# later rather than never.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

db="$sandbox/hub.db"
pid=
start_hub() {
  : >"$sandbox/hub.out"  # the last hub's address isn't this one's
  # The binary itself, not the allot function, so $! is the hub and stopping it stops it.
  "$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --db "$db" >"$sandbox/hub.out" 2>"$sandbox/hub.err" &
  pid=$!
  wait_for_hub "$pid" "$sandbox/hub.out" "$sandbox/hub.err"
  url="$(grep -o 'http://[^ ]*' "$sandbox/hub.out")" || fail "no hub address: $(cat "$sandbox/hub.out")"
}
stop_hub() { kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true; }
trap 'stop_hub; rm -rf "$sandbox"' EXIT

key="$(allot hub key add laptop --db "$db")"
start_hub

project="$sandbox/work/shop"
file="$(transcript "$project" s1 msg_1 30 4000)"
statusline_input "$project" "$file" 40 10 | allot statusline >/dev/null

# Nothing to push to yet.
if allot hub push 2>"$sandbox/err"; then fail "pushed without a hub"; fi
grep -q 'allot hub connect' "$sandbox/err" || fail "no hint to connect: $(cat "$sandbox/err")"
if echo "not-a-key" | allot hub connect "$url" 2>/dev/null; then fail "connected with a bad key"; fi
for unsafe in http://hub.example:8443 http://localhost.example; do
  rc=0; allot hub connect "$unsafe" --json <<<"$key" >"$sandbox/out" 2>"$sandbox/err" || rc=$?
  expect "refuse $unsafe" "$rc" 2
  jq -e --arg url "$unsafe" '.ok == false and (.error | contains($url) and contains("https://"))' "$sandbox/out" >/dev/null || fail "no HTTPS hint"
  [[ ! -e $ALLOT_CONFIG_DIR/hub ]] || fail "saved an unsafe URL"
done
connect_json() { allot hub connect "$1" --json <<<"$key"; }
check_hub_url_errors connect_json
for safe in https://hub.example:8443 http://127.2.3.4:80 'http://[::1]:8443' http://localhost; do
  allot hub connect "$safe" <<<"$key" >/dev/null || fail "refused $safe"
done
echo "$key" | allot hub connect "$url" >/dev/null
expect "the connection file is private" "$(stat -c %a "$ALLOT_CONFIG_DIR/hub")" 600
chmod 644 "$ALLOT_CONFIG_DIR/hub"
if allot hub push 2>"$sandbox/err"; then fail "pushed with a key others can read"; fi
grep -q 'chmod 600' "$sandbox/err" || fail "no reason for refusing the file: $(cat "$sandbox/err")"
chmod 600 "$ALLOT_CONFIG_DIR/hub"

# A proxy in the environment never gets a local hub's requests, or the key in them.
http_proxy=http://127.0.0.1:1 allot hub push --json >"$sandbox/out" || fail "push failed: $(cat "$sandbox/out")"
expect "pushed a message" "$(jq '[.pushed[].messages] | add' "$sandbox/out")" 1
[[ $(jq '[.pushed[].readings] | add' "$sandbox/out") -ge 1 ]] || fail "pushed no readings: $(cat "$sandbox/out")"
pools="$(allot hub pools --json --db "$db")"
expect "a pool from the push" "$(jq '.pools | length' <<<"$pools")" 1
expect "named by its account" "$(jq -r '.pools[0].account | length > 0' <<<"$pools")" true
if grep -qa "$sandbox/work" "$db"*; then fail "a path from this machine reached the hub"; fi

expect "a second push sends nothing" "$(allot hub push --json | jq -c '[([.pushed[].messages] | add), ([.pushed[].readings] | add)]')" "[0,0]"

# Linux routes 0.0.0.0 to the local listener, but it isn't a loopback address.
# Simulate a connection saved before the rule and push another message.
transcript "$project" s1 msg_legacy 20 1000 >/dev/null
sed -i 's/127\.0\.0\.1/0.0.0.0/' "$ALLOT_CONFIG_DIR/hub"
allot hub push --json >"$sandbox/out" 2>"$sandbox/err" || fail "legacy push failed"
expect "legacy push" "$(jq '[.pushed[].messages] | add' "$sandbox/out")" 1
expect "one warning per run" "$(grep -c 'sends its key unencrypted; reconnect with https://' "$sandbox/err")" 1
if grep -Fq "$key" "$sandbox/err"; then fail "warning leaked the key"; fi
allot hub connect "$url" <<<"$key" >/dev/null

# The hub goes down: the push fails and what it held is sent once it's back.
stop_hub
transcript "$project" s1 msg_2 20 1000 >/dev/null
if allot hub push --json 2>/dev/null >"$sandbox/out"; then fail "a push to a stopped hub succeeded: $(cat "$sandbox/out")"; fi
start_hub
echo "$key" | allot hub connect "$url" >/dev/null
expect "caught up" "$(allot hub push --json | jq '[.pushed[].messages] | add')" 1

allot hub disconnect
[[ ! -e $ALLOT_CONFIG_DIR/hub ]] || fail "disconnect left the connection"
