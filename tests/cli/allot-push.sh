#!/usr/bin/env bash
# allot-push, as Adjutant runs it after an agent's turn: the agent's records
# reach the hub under its project, account and machine, once, and nothing is
# lost when the hub is down.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

push_bin="$(dirname "$ALLOT_BIN")/../push/allot-push"
[[ -x $push_bin ]] || fail "no allot-push beside $ALLOT_BIN"
if ldd "$push_bin" | grep -i qt; then fail "allot-push links Qt"; fi

db="$sandbox/hub.db"
pid=
start_hub() {
  : >"$sandbox/hub.out"  # the last hub's address isn't this one's
  "$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --db "$db" >"$sandbox/hub.out" 2>"$sandbox/hub.err" &
  pid=$!
  wait_for_hub "$pid" "$sandbox/hub.out" "$sandbox/hub.err"
  url="$(grep -o 'http://[^ ]*' "$sandbox/hub.out")" || fail "no hub address: $(cat "$sandbox/hub.out")"
}
stop_hub() { kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true; }
trap 'stop_hub; rm -rf "$sandbox"' EXIT

(umask 077 && allot hub key add agents --db "$db" >"$sandbox/key")
start_hub

# The agent's VM: its own folders, and only what Adjutant gives it.
workspace="$sandbox/vm/workspace"
agent_push() {
  env -i PATH="$PATH" HOME="$sandbox/vm" ADJUTANT_STATE_DIR="$sandbox/vm/state" ADJUTANT_WORKSPACE="$workspace" \
    ADJUTANT_AGENT_NAME=agent-1 CLAUDE_CONFIG_DIR="$ALLOT_CLAUDE_DIR" ALLOT_ACCOUNT=work \
    ALLOT_HUB_URL="$url" ALLOT_TOKEN_FILE="$sandbox/key" "$@" "$push_bin"
}
transcript "$workspace" s1 msg_1 30 4000 >/dev/null
mkdir -p "$workspace/.git"
printf '[remote "origin"]\n\turl = https://git.example/me/shop.git\n' >"$workspace/.git/config"

expect "the version" "$("$push_bin" --version | cut -d' ' -f1)" allot-push
rc=0; agent_push ALLOT_HUB_URL= 2>"$sandbox/err" || rc=$?
expect "without a hub it isn't set up" "$rc" 2

rc=0; agent_push ALLOT_HUB_URL=http://hub.example 2>"$sandbox/err" || rc=$?
expect "no plain HTTP to other hosts" "$rc" 2
grep -q 'http://hub.example.*https://' "$sandbox/err" || fail "no HTTPS hint"
push_json() {
  env -i PATH="$PATH" ALLOT_HUB_URL="$1" ALLOT_CLIENT_CERT=/none ALLOT_CLIENT_KEY=/none "$push_bin" --json
}
check_hub_url_errors push_json
rc=0; push_json http://hub.example >"$sandbox/out" 2>"$sandbox/err" || rc=$?
expect "same rule with certificates" "$rc" 2
jq -e '.ok == false and (.error | contains("https://"))' "$sandbox/out" >/dev/null || fail "no JSON error"

rc=0; agent_push CLAUDE_CONFIG_DIR="$sandbox/none" >/dev/null 2>"$sandbox/err" || rc=$?
expect "a missing agent folder isn't success" "$rc" 1

# A proxy in the environment never gets a local hub's requests, or the key in them.
expect "a first push" "$(agent_push http_proxy=http://127.0.0.1:1)" "claude: 1 sent"
expect "a second sends nothing" "$(agent_push)" "claude: 0 sent"

# The hub goes down: the turn's usage waits for the next push.
stop_hub
transcript "$workspace" s1 msg_2 20 1000 >/dev/null
rc=0; agent_push >/dev/null 2>"$sandbox/err" || rc=$?
expect "a push to a stopped hub fails" "$rc" 1
grep -q "Can't reach the hub" "$sandbox/err" || fail "no reason: $(cat "$sandbox/err")"
start_hub
expect "caught up" "$(agent_push)" "claude: 1 sent"

# A key the hub doesn't know.
transcript "$workspace" s1 msg_3 10 1000 >/dev/null
echo alk_wrong >"$sandbox/wrong"
rc=0; agent_push ALLOT_TOKEN_FILE="$sandbox/wrong" >/dev/null 2>"$sandbox/err" || rc=$?
expect "a refused push fails" "$rc" 1
grep -q 'HTTP 401' "$sandbox/err" || fail "no reason: $(cat "$sandbox/err")"
if grep -q alk_wrong "$sandbox/err"; then fail "printed the key"; fi
expect "and is sent later" "$(agent_push)" "claude: 1 sent"

if grep -qa "$sandbox/vm" "$db"*; then fail "a path from the machine reached the hub"; fi
status="$(curl -s -H "Authorization: Bearer $(cat "$sandbox/key")" "$url/v1/status?provider=claude&account=work")"
expect "counted under its project" "$(jq -c '[.projects[].path]' <<<"$status")" '["shop"]'
expect "from its machine" "$(jq -c '[.machines[].name]' <<<"$status")" '["agent-1"]'

# Without ALLOT_ACCOUNT, the account Adjutant names this turn.
transcript "$workspace" s1 msg_4 10 1000 >/dev/null
expect "pushed under Adjutant's account" "$(agent_push ALLOT_ACCOUNT= ADJUTANT_ACCOUNT=side)" "claude: 1 sent"
status="$(curl -s -H "Authorization: Bearer $(cat "$sandbox/key")" "$url/v1/status?provider=claude&account=side")"
expect "counted under Adjutant's account" "$(jq -c '[.projects[].path]' <<<"$status")" '["shop"]'
