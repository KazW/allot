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

# Native usage: the state directory alone selects the scanner. A single
# session may switch accounts, even in the same millisecond.
usage="$sandbox/vm/state/usage"
mkdir -p "$usage"
native_push() { agent_push CLAUDE_CONFIG_DIR= ALLOT_ACCOUNT= ADJUTANT_ACCOUNT=current "$@"; }
native_status() { allot status --provider openai-chatgpt --fleet --fresh --account "$1" --json; }
allot hub connect "$url" <"$sandbox/key" >/dev/null
ledger="$usage/2026-12.jsonl"
record() {
  jq -nc --arg id "$1" --arg account "$2" '{provider:"openai-chatgpt",time:"2026-12-31T23:59:59.123456Z",
    model:"example",session_id:"shared",response_id:$id,account:$account,input_tokens:13,cached_input_tokens:5,
    output_tokens:7,reasoning_tokens:3}'
}
record a first >"$ledger"
record b second >>"$ledger"
record c first | tr -d '\n' >>"$ledger"
expect "complete lines pushed" "$(native_push)" "openai-chatgpt: 2 sent"
expect "partial append waits" "$(native_push)" "openai-chatgpt: 0 sent"
expect "cached and reasoning tokens included once" "$(native_status first | jq -c '[.windows,.projects[0].path, (.projects[0].allTime | .input,.cacheRead,.output,.total)]')" '[[],"shop",8,5,7,20]'
expect "same session other account" "$(native_status second | jq '.projects[0].allTime.total')" 20
printf '\n' >>"$ledger"
record d first | jq -c '.time="2027-01-01T00:00:00Z" | del(.cached_input_tokens,.reasoning_tokens)' >"$usage/2027-01.jsonl"
expect "finishes December and starts January" "$(native_push)" "openai-chatgpt: 2 sent"
expect "both months counted" "$(native_status first | jq '.projects[0].allTime.total')" 60
record e second >>"$ledger"
expect "explicit account override" "$(native_push ALLOT_PROJECT=another ALLOT_ACCOUNT=override)" "openai-chatgpt: 1 sent"
expect "explicit project" "$(native_status override | jq -r '.projects[0].path')" another
expect "nothing more" "$(native_push)" "openai-chatgpt: 0 sent"

# Desktop scan, report and SQLite outbox, using the same synthetic format.
export ADJUTANT_STATE_DIR="$sandbox/desktop"
mkdir -p "$ADJUTANT_STATE_DIR/usage"
ledger="$ADJUTANT_STATE_DIR/usage/2026-12.jsonl"
record ignored first >"$ADJUTANT_STATE_DIR/usage/2026-13.jsonl"
record ignored first >"$ADJUTANT_STATE_DIR/usage/other.jsonl"
{
  echo 'not json'
  record api first | jq -c '.provider="openai"'
  record other first | jq -c '.provider="anthropic"'
  record bad first | jq -c '.input_tokens="13"'
  record negative first | jq -c '.output_tokens=-5'
  record invalid first | jq -c '.cached_input_tokens=20'
  record error first | jq -c '.error="limit"'
  record unknown first | jq -c '.kind="future"'
  record missing first | jq -c 'del(.response_id)'
  record badtime first | jq -c '.time="bad"'
  record u1 first | jq -c 'del(.account,.session_id,.input_tokens,.cached_input_tokens,.reasoning_tokens)'
} >"$ledger"
scan_native() { allot scan --provider openai-chatgpt --json | jq .messages; }
expect "valid records only" "$(scan_native)" 1
expect "stable cursor" "$(scan_native)" 0
export ALLOT_PROJECT=shop
{
  record desk desktop
  record desk desktop
  record desk2 second
} >>"$ledger"
local_report="$(allot status --provider openai-chatgpt --all --json)"
expect "no guesses or duplicate responses" "$(jq -c '[.accounts[] | [.account.id,.projects[0].path,.projects[0].allTime.total]]' <<<"$local_report")" '[["desktop","shop",20],["second","shop",20],["unknown","unknown",7]]'
if grep -Eq 'percent|headroom|resetsAt|cost' <<<"$local_report"; then fail "unexpected plan estimate"; fi
push_native() { allot hub push --json | jq '.pushed[] | select(.provider=="openai-chatgpt") | .messages'; }
expect "desktop sends unique responses" "$(push_native)" 3
expect "desktop outbox drained" "$(push_native)" 0
expect "desktop and relay combined" "$(native_status second | jq '.projects[0].allTime.total')" 40
expect "unknown account survives push" "$(native_status unknown | jq '.projects[0].allTime.total')" 7

# No explicit workspace: don't send the working directory's name. Refusal
# must leave the new line available, and a replay must not inflate totals.
record retry third >>"$usage/2027-01.jsonl"
if native_push ADJUTANT_WORKSPACE= ALLOT_TOKEN_FILE="$sandbox/wrong" >/dev/null 2>&1; then
  fail "native push with an invalid key succeeded"
fi
expect "retry after refusal" "$(native_push ADJUTANT_WORKSPACE=)" "openai-chatgpt: 1 sent"
expect "unknown project" "$(native_status third | jq -r '.projects[0].path')" unknown
record retry third >>"$usage/2027-01.jsonl"
native_push ADJUTANT_WORKSPACE= >/dev/null
expect "replayed id counted once" "$(native_status third | jq '.projects[0].allTime.total')" 20

# The limits an account hits: from their own ledger, once, and never as usage.
limits="$sandbox/vm/state/limits"
mkdir -p "$limits"
limit() { # SECONDS_AGO [RETRY_AFTER as JSON]
  jq -nc --argjson ago "$1" --argjson retry "${2:-null}" '{time:((now - $ago) | todate),session_id:"s1",
    provider:"openai-chatgpt",account:"capped",model:"example",error_code:"usage_limit_reached"}
    + (if $retry == null then {} else {retry_after:$retry} end)'
}
capped() { allot hub pools --json --db "$db" | jq -c '.pools[] | select(.id=="openai-chatgpt-capped") | '"$1"; }
ask() { curl -s -H "Authorization: Bearer $(cat "$sandbox/key")" -H 'Content-Type: application/json' "$url$1" "${@:2}"; }
{ echo 'not json'; limit 21600 60; } >"$limits/2026-12.jsonl"
expect "the limit of an account without usage" "$(native_push)$(capped .id)" "openai-chatgpt: 0 sent, 1 limits"
record before capped | jq -c '.time=(now-25200|todate)' >>"$usage/2027-01.jsonl"
expect "its usage" "$(native_push)" "openai-chatgpt: 1 sent"
limit 21601 60 >>"$limits/2026-12.jsonl"
expect "an ended limit" "$(native_push)" "openai-chatgpt: 0 sent, 1 limits"
expect "is over" "$(capped '[.limited,.limitedAt,.retryAt,.headroom,[.windows[].percent]]')" '[false,null,null,null,[null,null]]'
limit 60 | tr -d '\n' >"$limits/2027-01.jsonl"
expect "a partial limit waits" "$(native_push)" "openai-chatgpt: 0 sent"
printf '\n' >>"$limits/2027-01.jsonl"
if native_push ALLOT_TOKEN_FILE="$sandbox/wrong" >/dev/null 2>&1; then fail "limits pushed with an invalid key"; fi
expect "the next month's limit" "$(native_push)" "openai-chatgpt: 0 sent, 1 limits"
expect "a limit is sent once" "$(native_push)" "openai-chatgpt: 0 sent"
expect "limited" "$(capped '[.limited,(.retryAt-.limitedAt)/3600000,.headroom,[.windows[].tokens]]')" '[true,5,0,[0,20]]'
allot hub pools --db "$db" | grep -q 'openai-chatgpt-capped.* 0.0% left (limited since' || fail "no limit in the text"
expect "in its status" "$(native_status capped | jq -c '[.pool.limited,(.projects|length)]')" '[true,1]'
allot status --provider openai-chatgpt --fleet --account capped | grep -q '^  limited since ' || fail "no limit in status"
metrics="$(ask /metrics)"
for name in headroom_percent limited; do
  grep -q "^allot_hub_pool_$name{pool=\"openai-chatgpt-capped\",.*account=\"capped\"} $([[ $name == limited ]] && echo 1 || echo 0)\$" \
    <<<"$metrics" || fail "no $name metric"
done
expect "budget holds even critical work" "$(ask '/v1/budget?provider=openai-chatgpt&account=capped&priority=critical' | jq -c '[.allow,.resetsAt]')" "[false,$(capped .retryAt)]"
expect "select passes it over" "$(ask /v1/select --data '{"strategy":"sequential","candidates":[
  {"id":"a","provider":"openai-chatgpt","account":"capped"},{"id":"b","provider":"openai-chatgpt","account":"first"}]}' | jq -r .selected.id)" b
record back capped | jq -c '.time=(now|todate)' >>"$usage/2027-01.jsonl"
expect "it answers again" "$(native_push)" "openai-chatgpt: 1 sent"
expect "and is let go" "$(capped '[.limited,.headroom,[.windows[].tokens]]')" '[false,null,[20,40]]'
# The plan's reset time, when Adjutant recorded one, replaces the 5 hours.
limit -60 | jq -c '.resets_in_seconds=3600' >>"$limits/2027-01.jsonl"
expect "a limit with a plan reset" "$(native_push)" "openai-chatgpt: 0 sent, 1 limits"
expect "ends at the reset" "$(capped '[.limited,(.retryAt-.limitedAt)/3600000]')" '[true,1]'
