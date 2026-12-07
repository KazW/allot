#!/usr/bin/env bash
# A daemon memory soak: `allot daemon` ticks every few seconds (ALLOT_TICK_MS)
# over a seeded history and exits after ALLOT_TICK_LIMIT ticks. Each tick reads
# weeks of history into memory to build the report, and the process must give
# that back: once a tick has finished and the daemon is idle (its CPU time
# stops moving, which is a fact about the process, not a guess at a delay)
# its private memory (Pss_Anon + Swap from /proc/PID/smaps_rollup) is sampled.
#
#   ALLOT_SOAK_TICKS     ticks to watch (default 6)
#   ALLOT_SOAK_PROJECTS  seeded projects (default 30), each with
#   ALLOT_SOAK_MESSAGES  this many messages over five weeks (default 1500)
#   ALLOT_SOAK_IDLE_KB   ceiling for the idle daemon (unset: only printed)
#   ALLOT_SOAK_PEAK_KB   ceiling for the biggest the daemon has ever been (see peak_kb), a tick's
#                        work included, which the idle samples between ticks can't see
#   ALLOT_SOAK_BOUND_KB  most it may grow between the second idle sample and
#                        the last (unset: only printed)
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/../cli/lib.bash"

ticks="${ALLOT_SOAK_TICKS:-6}" projects="${ALLOT_SOAK_PROJECTS:-30}" messages="${ALLOT_SOAK_MESSAGES:-1500}"
ceiling="${ALLOT_SOAK_IDLE_KB:-}" bound="${ALLOT_SOAK_BOUND_KB:-}" peak="${ALLOT_SOAK_PEAK_KB:-}"

now="$(date +%s)"
for ((p = 0; p < projects; p++)); do
  dir="$sandbox/work/proj$p"
  folder="$ALLOT_CLAUDE_DIR/projects/${dir//\//-}"
  mkdir -p "$folder" "$dir"
  jq -nc --arg cwd "$dir" --argjson now "$now" --argjson n "$messages" --argjson p "$p" \
    'range($n) as $i
     | ["claude-opus-5-5","claude-sonnet-5-5","claude-haiku-5","claude-fable-5-2"][($i + $p) % 4] as $model
     | {type:"assistant", timestamp:(($now - ($i * 35 * 86400 / $n | floor)) | todate | sub("Z$"; ".000Z")),
        sessionId:"s\($i % 7)", cwd:$cwd,
        message:{id:"m\($p)_\($i)", model:$model,
                 usage:{input_tokens:100, output_tokens:(500 + $i * 13 % 4000),
                        cache_read_input_tokens:(10000 + $i * 7 % 50000), cache_creation_input_tokens:(($i * 3) % 2000)}}}' \
    >"$folder/history.jsonl"
done
allot budget set "$sandbox/work/proj0" --weekly 30 --session 20 >/dev/null

ALLOT_TICK_MS=3000 ALLOT_TICK_LIMIT="$ticks" "$ALLOT_BIN" daemon 2>"$sandbox/daemon.err" &
daemon=$!
# A failure ends the daemon too, so a hung tick doesn't outlive the test.
fail() {
  kill "$daemon" 2>/dev/null || true
  echo "  $*" >&2
  exit 1
}

private_kb() { awk '/^(Pss_Anon|Swap):/ { kb += $2 } END { print kb }' "/proc/$daemon/smaps_rollup"; }

# The biggest the process has been, as private memory in KB: the kernel's
# high-water mark of resident pages (VmHWM, which no sampling can miss) less the
# file-backed ones (RssFile: libraries and the binary, the same size however
# much work is done and different on every machine). It is read at the end, and
# the mark never falls, so it covers every request or tick before it.
peak_kb() { awk '/^VmHWM:/ { hwm = $2 } /^RssFile:/ { file = $2 } END { print hwm - file }' "/proc/$daemon/status"; }
cpu() { awk '{ print $14 + $15 }' "/proc/$daemon/stat"; }

# Wait until the daemon has used no CPU for 0.4 s, then print its size. A
# daemon that stops while it is looked at (its last tick) prints nothing.
idle_kb() {
  local before after
  before="$(cpu)" || return 1
  while sleep 0.4; do
    after="$(cpu)" || return 1
    [[ $after != "$before" ]] || { private_kb; return 0; }
    before="$after"
  done
}

echo "tick private_kb"
samples=()
peak_now=0
for ((t = 1; t < ticks; t++)); do
  # Past the previous tick's work: the sample is of the idle wait before the next tick.
  kb="$(idle_kb)" || break
  samples+=("$kb")
  peak_now="$(peak_kb)"
  echo "$t $kb"
  sleep 3
done
status=0
wait "$daemon" || status=$?
[[ $status -eq 0 ]] || { cat "$sandbox/daemon.err" >&2; fail "daemon exited with status $status"; }
# A tick that failed (no database, no budgets) is counted and still exits 0, and
# has nothing to retain: the only line on stderr may be the tick count.
[[ $(grep -vc "ticks$" "$sandbox/daemon.err" || true) -eq 0 ]] || { cat "$sandbox/daemon.err" >&2; fail "daemon wrote to stderr"; }
((${#samples[@]} >= 3)) || fail "only ${#samples[@]} idle samples: the daemon finished too soon to judge"

last="${samples[-1]}" warm="${samples[1]}"
echo "idle after warm-up ${warm} KB, last ${last} KB, peak ${peak_now} KB"
if [[ -n $ceiling ]]; then
  ((last <= ceiling)) || fail "the idle daemon holds $last KB (ceiling $ceiling KB)"
fi
if [[ -n $peak ]]; then
  ((peak_now <= peak)) || fail "the daemon's peak was $peak_now KB (bound $peak KB) over $ticks ticks"
fi
if [[ -n $bound ]]; then
  ((last - warm <= bound)) || fail "the daemon grew by $((last - warm)) KB over $ticks ticks (bound $bound KB)"
fi
