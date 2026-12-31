#!/usr/bin/env bash
# The window's fleet scope: without a hub a saved "fleet" scope shows this
# machine; with one it shows the hub's report, also when no scope was saved, and, once the hub can't be
# reached, its last answer. Switching to a fleet that can't be read leaves none
# of this machine's usage on show. None of it crashes or warns.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

db="$sandbox/hub.db"
pid=
stop_hub() { kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true; }
trap 'stop_hub; rm -rf "$sandbox"' EXIT

# The window, offscreen, until its screenshot; fails on a crash or a warning.
open_window() {
  local name=$1 status=0
  QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 QT_MESSAGE_PATTERN='QTMSG[%{type}] %{message}' \
    ALLOT_SCREENSHOT="$sandbox/shot-$name.png" timeout -k 2 30 "$ALLOT_BIN" open 2>"$sandbox/stderr" || status=$?
  ((status == 0)) || fail "the window ($name) exited $status: $(head -c 400 "$sandbox/stderr")"
  [[ -s $sandbox/shot-$name.png ]] || fail "the window ($name) saved no screenshot"
  problems="$(sandbox_qt_problems <"$sandbox/stderr")"
  [[ -z $problems ]] || fail "the window ($name) warned: $problems"
}

# This machine's own usage, which must never show as the fleet's.
project="$sandbox/work/app"
file="$(transcript "$project" s1 msg_1 30 4000)"
statusline_input "$project" "$file" 20 10 | allot statusline >/dev/null

mkdir -p "$XDG_CONFIG_HOME/allot"
printf '[General]\nscope=fleet\n' >"$XDG_CONFIG_HOME/allot/window.conf"
open_window no-hub
grep -q 'scope=fleet' "$XDG_CONFIG_HOME/allot/window.conf" || fail "the window rewrote the scope without a hub"

key="$(allot hub key add laptop --db "$db")"
"$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --db "$db" >"$sandbox/hub.out" 2>"$sandbox/hub.err" &
pid=$!
wait_for_hub "$pid" "$sandbox/hub.out" "$sandbox/hub.err"
url="$(grep -o 'http://[^ ]*' "$sandbox/hub.out")"
now=$(($(date +%s) * 1000))
batch="$(jq -nc --argjson now "$now" --argjson later "$((now + 86400000))" '{machine: "vm-1",
  messages: [{provider: "claude", id: "c1", ts: $now, project: "shop", session: "v1", account: "team", input: 10, output: 20}],
  readings: [{provider: "claude", ts: $now, source: "statusline", window: "weekly", percent: 40, resetsAt: $later, account: "team"}]}')"
code="$(curl -sS -o /dev/null -w '%{http_code}' -H "Authorization: Bearer $key" -H 'Content-Type: application/json' \
  --data "$batch" "$url/v1/ingest")"
expect "the push" "$code" 200
echo "$key" | allot hub connect "$url" >/dev/null

fleet_read() { [[ -n $(ls "$ALLOT_STATE_DIR/fleet-cache" 2>/dev/null) ]]; }

# With a hub, a scope saved as this machine stays, and the hub isn't asked.
test_saved_local_scope_stays_local() {
  printf '[General]\nscope=local\n' >"$XDG_CONFIG_HOME/allot/window.conf"
  open_window saved-local
  ! fleet_read || fail "the window read the fleet with this machine's scope saved"
  grep -q 'scope=local' "$XDG_CONFIG_HOME/allot/window.conf" || fail "the window rewrote this machine's saved scope"
}

# With a hub and no saved scope, the window opens on the fleet.
test_hub_without_saved_scope_opens_on_fleet() {
  rm -f "$XDG_CONFIG_HOME/allot/window.conf"
  open_window default-scope
  fleet_read || fail "the window didn't open on the fleet with a hub and no saved scope"
  rm -r "$ALLOT_STATE_DIR/fleet-cache"
}

test_saved_local_scope_stays_local
test_hub_without_saved_scope_opens_on_fleet

printf '[General]\nscope=fleet\n' >"$XDG_CONFIG_HOME/allot/window.conf"
open_window fleet
fleet_read || fail "the window didn't read the fleet"

# Another hub while the window is open, which can't be reached and said nothing
# before: the first hub's usage goes, as in a window opened on the second.
rm -r "$ALLOT_STATE_DIR/fleet-cache"
cp "$XDG_CONFIG_HOME/allot/hub" "$sandbox/hub-a"
sed "s|$url|http://127.0.0.1:1|" "$sandbox/hub-a" >"$sandbox/hub-b"
! cmp -s "$sandbox/hub-a" "$sandbox/hub-b" || fail "the second hub's connection is the first's"
(
  for _ in {1..200}; do
    if compgen -G "$ALLOT_STATE_DIR/fleet-cache/*/status*" >/dev/null; then
      cp "$sandbox/hub-b" "$XDG_CONFIG_HOME/allot/hub"
      exit 0
    fi
    sleep 0.05
  done
  exit 1
) &
change=$!
ALLOT_SCREENSHOT_SCOPE=fleet open_window changed-hub
wait "$change" || fail "the window didn't read the first hub"
open_window second-hub
cmp -s "$sandbox/shot-changed-hub.png" "$sandbox/shot-second-hub.png" || fail "the first hub's usage stayed on show as the second's"
cp "$sandbox/hub-a" "$XDG_CONFIG_HOME/allot/hub"
open_window first-hub

stop_hub
open_window stale

# No hub and no last answer: after a switch from this machine, the window is
# the same as one opened on the fleet, which never read this machine's usage.
rm -r "$ALLOT_STATE_DIR/fleet-cache"
printf '[General]\nscope=local\n' >"$XDG_CONFIG_HOME/allot/window.conf"
open_window local
ALLOT_SCREENSHOT_SCOPE=fleet open_window switched
grep -q 'scope=fleet' "$XDG_CONFIG_HOME/allot/window.conf" || fail "the window didn't save the scope"
open_window offline
cmp -s "$sandbox/shot-switched.png" "$sandbox/shot-offline.png" || fail "this machine's usage stayed on show as the fleet's"
! cmp -s "$sandbox/shot-local.png" "$sandbox/shot-offline.png" || fail "the local window shows no usage to tell apart"
