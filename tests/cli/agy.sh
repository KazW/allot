#!/usr/bin/env bash
# Antigravity is offered once agy looks installed: the daemon's tick reads its
# transcripts and polls `agy usage` (a stub here, never the real agy), and
# status --provider agy reports its windows. Without agy, nothing changes.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

# Not installed: only Claude is offered, and agy is an unknown provider.
if allot status --provider agy --json >"$sandbox/out" 2>/dev/null; then fail "agy was offered without being installed"; fi
expect "the error lists what there is" "$(jq -r .error "$sandbox/out")" "--provider takes claude; not agy"
if allot agy status >/dev/null 2>&1; then fail "allot agy status worked without agy"; fi

# Installed: its folder and a binary that answers like `agy usage --json`.
brain="$ALLOT_AGY_DIR/antigravity-cli/brain/conv1/.system_generated/logs"
mkdir -p "$brain"
now="$(date -u +%Y-%m-%dT%H:%M:%SZ)"
jq -nc --arg now "$now" '{step_index:0, source:"MODEL", type:"PLANNER_RESPONSE", status:"DONE", created_at:$now,
  model:"gemini-4-neon-high", input_tokens:1000, cache_read_tokens:5000, output_tokens:100}' >"$brain/transcript.jsonl"
reset="$(date -u -d '+3 days' +%Y-%m-%dT%H:%M:%SZ)"
cat >"$sandbox/agy" <<SH
#!/bin/sh
echo "\$*" >>"$sandbox/agy.log"
cat <<'J'
{"status":"SUCCESS","command":{"name":"usage","data":{"groups":[
 {"name":"Gemini Models","buckets":[
  {"id":"gemini-weekly","window":"weekly","remaining_fraction":0.9,"reset_time":"$reset"},
  {"id":"gemini-5h","window":"5h","remaining_fraction":0.8,"reset_time":"$reset"}]},
 {"name":"Claude and GPT models","buckets":[
  {"id":"3p-5h","window":"5h","remaining_fraction":0.7,"reset_time":"$reset"},
  {"id":"3p-weekly","window":"weekly","remaining_fraction":1,"reset_time":"1970-01-01T00:00:00Z"}]}]}}}
J
SH
chmod +x "$sandbox/agy"
export ALLOT_AGY_BIN="$sandbox/agy"

# One daemon tick: polls agy usage, reads the transcript, imports the readings.
ALLOT_TICK_LIMIT=1 "$ALLOT_BIN" daemon 2>"$sandbox/err" || fail "the daemon failed: $(cat "$sandbox/err")"
expect "agy usage was asked once, with --json" "$(cat "$sandbox/agy.log")" "usage --json"

status="$(allot status --all --provider agy --json)"
expect "the provider" "$(jq -r .provider <<<"$status")" agy
expect "the windows" "$(jq -r '[.windows[].id] | join(",")' <<<"$status")" \
  "agy.gemini.weekly,agy.gemini.5h,agy.other.weekly,agy.other.5h"
expect "compact window labels" "$(jq -r '[.windows[].shortLabel] | join(",")' <<<"$status")" \
  "Gemini weekly,Gemini 5h,Claude/GPT weekly,Claude/GPT 5h"
expect "the weekly reading" "$(jq -r '.["agy.gemini.weekly"].lastReading * 100 | round' <<<"$status")" 1000
expect "the 5-hour reading" "$(jq -r '.["agy.gemini.5h"].lastReading * 100 | round' <<<"$status")" 2000
# The untouched third-party weekly bucket reads as nothing used and no window running.
expect "the third-party window is read untouched" \
  "$(jq -c '.["agy.other.weekly"] | [.known, .lastReading, .resetsAt]' <<<"$status")" '[true,0,""]'
expect "tokens counted" "$(jq -r '.projects[0]["agy.gemini.weekly"].tokens.output' <<<"$status")" 100

# A narrow status line still names each active model group and window.
line="$(COLUMNS=80 allot statusline --provider agy <<<'{}')"
[[ $line == *"Gemini weekly"*"Gemini 5h"*"Claude/GPT 5h"* ]] || fail "missing compact labels: $line"

# Claude is untouched: its report is its own, with no agy window in it.
claude="$(allot status --all --json)"
expect "claude's provider" "$(jq -r .provider <<<"$claude")" claude
expect "claude has no agy rows" "$(jq -r '.projects | length' <<<"$claude")" 0
