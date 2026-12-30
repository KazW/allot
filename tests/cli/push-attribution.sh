#!/usr/bin/env bash
# Which run allot-push says each record is of, on the wire to a real hub. The
# synthetic ledgers in attribution/ are what Adjutant writes; the names of the
# cases are those of the fixtures it shares with the hub's other readers.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

here="$(cd "$(dirname "$0")" && pwd)"
push_bin="$(dirname "$ALLOT_BIN")/../push/allot-push"
db="$sandbox/hub.db"
sent="$sandbox/sent.jsonl"
pids=()
stop() {
  local pid
  for pid in "${pids[@]}"; do kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true; done
}
trap 'stop; rm -rf "$sandbox"' EXIT

(umask 077 && allot hub key add agents --db "$db" >"$sandbox/key")
"$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --db "$db" >"$sandbox/hub.out" 2>"$sandbox/hub.err" &
pids+=($!)
wait_for_hub "$!" "$sandbox/hub.out" "$sandbox/hub.err"
hub="$(grep -o 'http://[^ ]*' "$sandbox/hub.out")"
mkdir "$sandbox/tap"
# -B: no bytecode of hub_proto.py in the checkout.
python3 -B "$here/ingest_tap.py" "$hub" "$sent" "$sandbox/tap" >"$sandbox/tap.out" 2>"$sandbox/tap.err" &
pids+=($!)
wait_for_hub "$!" "$sandbox/tap.out" "$sandbox/tap.err" listening "the tap"
tap="$(grep -o 'http://[^ ]*' "$sandbox/tap.out")"

# push <machine> [NAME=value...]: what a machine of that name sends, with the
# environment of Adjutant's hook in run_now. What it sent is then in $sent.
push() {
  local machine="$1"; shift
  : >"$sent"
  env -i PATH="$PATH" HOME="$sandbox/$machine" ALLOT_HUB_URL="$tap" ALLOT_TOKEN_FILE="$sandbox/key" \
    ALLOT_MACHINE="$machine" ALLOT_PROJECT=shop ALLOT_STATE_DIR="$sandbox/$machine/allot" \
    ADJUTANT_AGENT_ID=agt_now ADJUTANT_RUNTIME=acp FLOW_TEAM_ID=tm_sample FLOW_PROJECT_ID=prj_sample \
    FLOW_INSTANCE_ID=ins_sample FLOW_WORK_ITEM_ID=wi_now FLOW_WORKER_RUN_ID=run_now "$@" "$push_bin"
}
# Each record sent as "id run" ("-": no attribution at all, "none": one without a run), sorted.
runs() {
  jq -rs '[.[].messages[] | .id + " " + (if has("attribution") then .attribution.flowWorkerRunId // "none" else "-" end)]
    | sort | join(", ")' "$sent"
}
total() { # <provider> <account>
  curl -s -H "Authorization: Bearer $(cat "$sandbox/key")" "$hub/v1/status?provider=$1&account=$2" \
    | jq -c '[.projects[].allTime | .input,.cacheRead,.output,.total]'
}
stamped() { # <agent> <work item> <run> <turn>
  jq -nSc --arg agent "$1" --arg item "$2" --arg run "$3" --arg turn "$4" '{agentId:$agent,runtime:"adjutant-native",
    flowTeamId:"tm_sample",flowProjectId:"prj_sample",flowInstanceId:"ins_sample",flowWorkItemId:$item,
    flowWorkerRunId:$run,turnId:$turn}'
}
# A ledger may hold any run's lines, so the pushing process's own run, and its
# word that a transcript folder has one run, never reach it.
vouched=(ALLOT_SINGLE_RUN=1)

# 1. A native turn of two responses, and the same sent again.
mkdir -p "$sandbox/native/state/usage"
cp "$here/attribution/native-turn.jsonl" "$sandbox/native/state/usage/2026-12.jsonl"
native=(ADJUTANT_STATE_DIR="$sandbox/native/state" "${vouched[@]}")
expect "a native turn" "$(push native "${native[@]}")" "openai-chatgpt: 2 sent"
turn="$(stamped agt_worker_01 wi_sample01 run_01 msg_turn_nat_01)"
expect "both responses are of its run" "$(jq -Sc '.messages[].attribution' "$sent")" "$turn"$'\n'"$turn"
expect "its session stays" "$(jq -c '[.messages[].session] | unique' "$sent")" '["sess_nat_01"]'
expect "its tokens" "$(total openai-chatgpt sub-a)" '[900,1800,350,3050]'
cp "$sent" "$sandbox/first.jsonl"
expect "nothing is new" "$(push native "${native[@]}")" "openai-chatgpt: 0 sent"
rm -r "$sandbox/native/allot"
expect "a replay" "$(push native "${native[@]}")" "openai-chatgpt: 2 sent"
cmp "$sent" "$sandbox/first.jsonl" || fail "a replay sends something else"
expect "counts once" "$(total openai-chatgpt sub-a)" '[900,1800,350,3050]'

# 2. The first request hits the limit: no usage file, on a machine without any.
mkdir -p "$sandbox/limited/state/limits"
cp "$here/attribution/native-limit.jsonl" "$sandbox/limited/state/limits/2026-12.jsonl"
expect "a limit first" "$(push limited ADJUTANT_STATE_DIR="$sandbox/limited/state" "${vouched[@]}")" \
  "openai-chatgpt: 0 sent, 1 limits"
expect "is of its run" "$(jq -Sc '.limits[].attribution' "$sent")" \
  "$(stamped agt_worker_02 wi_sample02 run_02 msg_turn_nat_02)"

# 3. Lines from before Adjutant said, and of two runs, in one batch.
mkdir -p "$sandbox/mixed/state/usage"
cp "$here/attribution/native-mixed.jsonl" "$sandbox/mixed/state/usage/2026-12.jsonl"
mixed=(ADJUTANT_STATE_DIR="$sandbox/mixed/state" "${vouched[@]}")
expect "a mixed ledger" "$(push mixed "${mixed[@]}")" "openai-chatgpt: 3 sent"
expect "in one batch" "$(jq -s length "$sent")" 1
expect "each line has its own run" "$(runs)" "resp_05a run_05a, resp_05b run_05b, resp_old -"

# 4. Transcripts, which name no run. One run's own folder, vouched for:
claude="$ALLOT_CLAUDE_DIR"
export ALLOT_CLAUDE_DIR="$sandbox/isolated"
transcript "$sandbox/w" acp_sess_03 resp_acp_03 5 100 >/dev/null
isolated=(CLAUDE_CONFIG_DIR="$ALLOT_CLAUDE_DIR" ALLOT_ACCOUNT=acp-one)
expect "an isolated run" "$(push isolated "${isolated[@]}" "${vouched[@]}")" "claude: 1 sent"
expect "is the caller's" "$(jq -Sc '.messages[].attribution' "$sent")" \
  '{"agentId":"agt_now","flowInstanceId":"ins_sample","flowProjectId":"prj_sample","flowTeamId":"tm_sample","flowWorkItemId":"wi_now","flowWorkerRunId":"run_now","runtime":"adjutant-acp"}'
expect "its usage" "$(total claude acp-one)" '[100,10000,100,10200]'
# The same without the word for it. Usage is sent all the same.
expect "nobody vouches" "$(push unvouched "${isolated[@]}")$(runs)" "claude: 1 sentresp_acp_03 -"
# Without a run to name it is the agent's, and the word for a run adds nothing.
agent_alone='{"agentId":"agt_now","runtime":"adjutant-acp"}'
expect "no run named" "$(push unnamed "${isolated[@]}" "${vouched[@]}" FLOW_WORKER_RUN_ID=)$(runs)" \
  "claude: 1 sentresp_acp_03 none"
expect "is the agent's alone" "$(jq -Sc '.messages[].attribution' "$sent")" "$agent_alone"

# A persistent ACP VM: one agent's own folder, no run and nobody vouching. The
# Flow names push() sets are still there, and none is sent.
persistent=("${isolated[@]}" FLOW_WORKER_RUN_ID=)
expect "a persistent ACP VM" "$(push persistent "${persistent[@]}")" "claude: 1 sent"
expect "sends its agent and no Flow" "$(jq -Sc '.messages[].attribution' "$sent")" "$agent_alone"
expect "no agent named" "$(push agentless "${persistent[@]}" ADJUTANT_AGENT_ID=)$(runs)" "claude: 1 sentresp_acp_03 -"

# Two runs at once, and an older one, in a shared folder.
export ALLOT_CLAUDE_DIR="$sandbox/shared"
transcript "$sandbox/w" acp_sess_old resp_acp_old 90 100 >/dev/null
transcript "$sandbox/w" acp_sess_a resp_acp_a1 5 100 >/dev/null
transcript "$sandbox/w" acp_sess_b resp_acp_b1 4 100 >/dev/null
expect "a shared folder" "$(push shared CLAUDE_CONFIG_DIR="$ALLOT_CLAUDE_DIR" ALLOT_ACCOUNT=acp-shared)" "claude: 3 sent"
expect "is nobody's" "$(runs)" "resp_acp_a1 -, resp_acp_b1 -, resp_acp_old -"
expect "but counted" "$(total claude acp-shared)" '[300,30000,300,30600]'

# Two workers on a mount that starts empty: neither takes the other's.
export ALLOT_CLAUDE_DIR="$sandbox/mount"
mkdir -p "$ALLOT_CLAUDE_DIR/projects"
mount=(CLAUDE_CONFIG_DIR="$ALLOT_CLAUDE_DIR" ALLOT_ACCOUNT=acp-mount)
expect "an empty mount" "$(push worker-a "${mount[@]}")" "claude: 0 sent"
transcript "$sandbox/w" acp_sess_wa resp_acp_wa 5 100 >/dev/null
transcript "$sandbox/w" acp_sess_wb resp_acp_wb 4 100 >/dev/null
for worker in a b; do
  expect "worker $worker" "$(push "worker-$worker" "${mount[@]}" FLOW_WORKER_RUN_ID="run_$worker")$(runs)" \
    "claude: 2 sentresp_acp_wa -, resp_acp_wb -"
done

# The usual folder isn't the run's because a run is vouched for: only one that
# is named is read, and a ledger beside it still speaks for itself.
export ALLOT_CLAUDE_DIR="$sandbox/fallback/.claude"
transcript "$sandbox/w" acp_sess_usual resp_acp_usual 5 100 >/dev/null
mkdir -p "$sandbox/fallback/state/usage"
cp "$here/attribution/native-mixed.jsonl" "$sandbox/fallback/state/usage/2026-12.jsonl"
fallback=(ADJUTANT_STATE_DIR="$sandbox/fallback/state" "${vouched[@]}")
expect "an unnamed folder" "$(push fallback "${fallback[@]}")" "openai-chatgpt: 3 sent"
expect "isn't the run's" "$(runs)" "resp_05a run_05a, resp_05b run_05b, resp_old -"
rm -r "$sandbox/fallback/allot"
expect "both at once" "$(push fallback "${fallback[@]}" "${isolated[@]}")" $'claude: 1 sent\nopenai-chatgpt: 3 sent'
expect "each by its own rule" "$(runs)" "resp_05a run_05a, resp_05b run_05b, resp_acp_03 run_now, resp_old -"
export ALLOT_CLAUDE_DIR="$claude"
