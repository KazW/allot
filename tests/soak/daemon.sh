#!/usr/bin/env bash
# A daemon soak for the sanitizer build: `allot daemon` ticks every 100 ms
# (ALLOT_TICK_MS) while this script feeds it transcripts and plan readings, so
# every tick scans, imports readings, and builds the report that refits the
# calibration (ReportService::build, cachedFit, Calibration::fit) and raises
# budget alerts. The daemon exits after ALLOT_TICK_LIMIT ticks; a sanitizer
# report kills it with a non-zero status.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/../cli/lib.bash"

ticks="${ALLOT_SOAK_TICKS:-150}"
app="$sandbox/work/app" docs="$sandbox/work/docs"
mkdir -p "$app" "$docs"

# Budgets low enough that both projects cross near and over, then a new
# window (below) starts the alerts again.
allot budget set "$app" --weekly 3 --session 2 --fable 1 >/dev/null
allot budget set "$docs" --weekly 40 --session 30 >/dev/null

# Two accounts, so the report is built (and refitted) for each of them.
mkdir -p "$sandbox/work-home"
jq -n --arg home "$sandbox/work-home" \
  '{active:"main", accounts:[{id:"main", label:"Main", home:"", primary:true}, {id:"work", label:"Work", home:$home}]}' \
  >"$ALLOT_ACCOUNTS"

# One plan record: both accounts' weekly, session and Fable readings at step
# <i>. The percent climbs for 25 steps, then a new window (a different reset)
# starts: three hours on, as a reset more than two hours off is a new window,
# and the window stays under way (a week on would start in the future, with
# nothing to count), so the alerts start again however far the daemon has got.
reading() {
  local i="$1" epoch=$(($1 / 25)) step=$(($1 % 25))
  local reset
  reset="$(date -u -d "+3 days +$((epoch * 3)) hours" +%Y-%m-%dT%H:%M:%SZ)"
  jq -n --argjson at "$(($(date +%s) * 1000))" --arg reset "$reset" \
    --argjson w "$((step * 3 + 2))" --argjson s "$((step * 3 + 1))" --argjson f "$((step * 2 + 3))" \
    'def limits($k): [{label:"Weekly (7-day)", percent:(($w*$k)/100), resetsAt:$reset},
                      {label:"Session (5-hour)", percent:(($s*$k)/100), resetsAt:$reset},
                      {label:"Fable Weekly", percent:(($f*$k)/100), resetsAt:$reset}];
     {accounts:[{id:"main", fetchedAt:$at, limits:limits(1)}, {id:"work", fetchedAt:$at, limits:limits(0.5)}]}' \
    >"$ALLOT_OMARCHY_USAGE.tmp"
  mv "$ALLOT_OMARCHY_USAGE.tmp" "$ALLOT_OMARCHY_USAGE"
}

# Seed history so the first fits have something to chew on.
for i in 1 2 3 4 5 6; do
  transcript "$app" s0 "seed_$i" "$((120 - i * 10))" "$((i * 800))" >/dev/null
  transcript "$docs" s0 "seed_d$i" "$((115 - i * 10))" "$((i * 500))" claude-fable-5-2 >/dev/null
done
reading 0

ALLOT_TICK_MS=100 ALLOT_TICK_LIMIT="$ticks" "$ALLOT_BIN" daemon 2>"$sandbox/daemon.err" &
daemon=$!

# Keep feeding until the daemon has taken its last tick.
i=1
while kill -0 "$daemon" 2>/dev/null; do
  transcript "$app" s1 "msg_$i" "$((i % 50))" "$((300 + i * 40))" >/dev/null
  transcript "$docs" s2 "msg_d$i" "$((i % 50))" "$((200 + i * 25))" claude-fable-5-2 >/dev/null
  # Several model families, so the fit has more than one column.
  transcript "$app" s3 "msg_s$i" "$((i % 40))" "$((100 + i * 10))" claude-sonnet-4-5 >/dev/null
  transcript "$docs" s4 "msg_h$i" "$((i % 40))" "$((50 + i * 5))" claude-haiku-4-5 >/dev/null
  reading "$i"
  i=$((i + 1))
  sleep 0.08
done
status=0
wait "$daemon" || status=$?
[[ $status -eq 0 ]] || { cat "$sandbox/daemon.err" >&2; fail "daemon exited with status $status"; }
grep -q "allot daemon: $ticks ticks" "$sandbox/daemon.err" || { cat "$sandbox/daemon.err" >&2; fail "daemon did not finish $ticks ticks"; }
# No stderr noise besides the tick count: sanitizers print there too.
[[ $(grep -vc "ticks$" "$sandbox/daemon.err" || true) -eq 0 ]] || { cat "$sandbox/daemon.err" >&2; fail "daemon wrote to stderr"; }

alerts=$(grep -c '^notify-send' "$sandbox/stub.log" 2>/dev/null || true)
[[ ${alerts:-0} -gt 0 ]] || fail "no budget alert was raised, so the alert path wasn't exercised"
echo "soak: $ticks daemon ticks, $i feed rounds, $alerts alerts"
