#!/usr/bin/env bash
# An MCP server soak: one `allot mcp` process answers many requests over stdio
# on a seeded history (a client keeps the server for days, so memory that
# every request leaves behind adds up), while a transcript grows under it so
# each request also syncs. Private memory (Pss_Anon + Swap from
# /proc/PID/smaps_rollup, the part that pages out to zram and stays) is
# sampled as it goes. The server ends with this script: its stdin closes.
#
#   ALLOT_SOAK_CALLS     requests after initialize (default 600)
#   ALLOT_SOAK_SAMPLES   how many samples to print (default 10)
#   ALLOT_SOAK_PROJECTS  seeded projects (default 30), each with
#   ALLOT_SOAK_MESSAGES  this many messages over five weeks (default 400)
#   ALLOT_SOAK_BOUND_KB  fail if private memory grew by more than this between
#                        the warm-up (the first quarter of the calls) and the
#                        end; unset, the curve is only printed
#   ALLOT_SOAK_FRESH_KB  fail if a fresh server (after its first answer) is bigger
#   ALLOT_SOAK_IDLE_KB   likewise, between the fresh server and its biggest sample: the
#                        history a request reads must not stay with the process
#   ALLOT_SOAK_PEAK_KB   fail if the biggest the server has ever been (see peak_kb) is more
#                        than this: a request must not read the history into memory
#                        and give it back, which a sample taken between requests can't see
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/../cli/lib.bash"

calls="${ALLOT_SOAK_CALLS:-600}" samples="${ALLOT_SOAK_SAMPLES:-10}"
projects="${ALLOT_SOAK_PROJECTS:-30}" messages="${ALLOT_SOAK_MESSAGES:-400}"
bound="${ALLOT_SOAK_BOUND_KB:-}" idle="${ALLOT_SOAK_IDLE_KB:-}" fresh="${ALLOT_SOAK_FRESH_KB:-}"
peak="${ALLOT_SOAK_PEAK_KB:-}"

# History: <messages> assistant messages per project, spread over five weeks,
# in a few sessions, with several models.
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
grow="$(ls "$ALLOT_CLAUDE_DIR"/projects/*proj0/history.jsonl)"

coproc SERVER { cd "$sandbox/work/proj0" && exec "$ALLOT_BIN" mcp; }
server="$SERVER_PID"
# A failure ends the server too: one that hangs would not notice its stdin closing.
fail() {
  kill "$server" 2>/dev/null || true
  echo "  $*" >&2
  exit 1
}

# Private memory in KB: anonymous pages resident plus those swapped out.
private_kb() { awk '/^(Pss_Anon|Swap):/ { kb += $2 } END { print kb }' "/proc/$server/smaps_rollup"; }

# The biggest the process has been, as private memory in KB: the kernel's
# high-water mark of resident pages (VmHWM, which no sampling can miss) less the
# file-backed ones (RssFile: libraries and the binary, the same size however
# much work is done and different on every machine). It is read at the end, and
# the mark never falls, so it covers every request or tick before it.
peak_kb() { awk '/^VmHWM:/ { hwm = $2 } /^RssFile:/ { file = $2 } END { print hwm - file }' "/proc/$server/status"; }

id=0
# request <method> [params json]: send it and read the one-line response.
request() {
  id=$((id + 1))
  printf '{"jsonrpc":"2.0","id":%d,"method":"%s","params":%s}\n' "$id" "$1" "${2:-{\}}" >&"${SERVER[1]}"
  IFS= read -r -t 60 -u "${SERVER[0]}" reply || fail "no answer to $1 (request $id)"
  [[ $reply != *'"error":{'* ]] || fail "error answering $1: $reply"
  [[ $reply != *'"isError":true'* ]] || fail "tool error answering $1: $reply"
  return 0
}

request initialize '{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"soak","version":"1"}}'
printf '{"jsonrpc":"2.0","method":"notifications/initialized"}\n' >&"${SERVER[1]}"
request tools/list
fresh_kb="$(private_kb)"
if [[ -n $fresh ]]; then
  ((fresh_kb <= fresh)) || fail "a fresh server holds $fresh_kb KB (ceiling $fresh KB)"
fi

step=$((calls / samples))
((step > 0)) || step=1
warm=$((calls / 4)) warm_kb="" first_kb="$(private_kb)" peak_kb=0
echo "calls private_kb"
echo "0 $first_kb"
for ((i = 1; i <= calls; i++)); do
  case $((i % 8)) in
    0) request tools/call "{\"name\":\"budget_status\",\"arguments\":{\"directory\":\"$sandbox/work/proj$((i % projects))\"}}" ;;
    1) request tools/call '{"name":"usage_report","arguments":{}}' ;;
    2) request tools/call '{"name":"usage_report","arguments":{"week":-1}}' ;;
    3) request tools/call "{\"name\":\"usage_report\",\"arguments\":{\"week\":\"$(date -u -d "-$((i % 30)) days" +%F)\"}}" ;;
    4) request resources/read '{"uri":"skill://budget/SKILL.md"}' ;;
    5) request skills/list ;;
    6) request tools/list ;;
    7) request tools/call '{"name":"budget_status","arguments":{}}' ;;
  esac
  # A session that keeps writing: every tenth request has something new to sync.
  if ((i % 10 == 0)); then
    printf '{"type":"assistant","timestamp":"%s","sessionId":"live","cwd":"%s","message":{"id":"live%d","model":"claude-opus-5-5","usage":{"input_tokens":100,"output_tokens":900,"cache_read_input_tokens":20000,"cache_creation_input_tokens":0}}}\n' \
      "$(date -u +%Y-%m-%dT%H:%M:%S.000Z)" "$sandbox/work/proj0" "$i" >>"$grow"
  fi
  ((i != warm)) || warm_kb="$(private_kb)"
  if ((i % step == 0)); then
    now_kb="$(private_kb)"
    echo "$i $now_kb"
    ((now_kb <= peak_kb)) || peak_kb=$now_kb
  fi
done
last_kb="$(private_kb)"
peak_now="$(peak_kb)"
echo "fresh start ${first_kb} KB, after warm-up ${warm_kb:-$first_kb} KB, end ${last_kb} KB, peak ${peak_now} KB"
# stdin closes: the server ends, and a sanitizer's report on the way out is its status.
eval "exec ${SERVER[1]}>&-"
status=0
wait "$server" || status=$?
[[ $status -eq 0 ]] || fail "allot mcp exited with status $status"
if [[ -n $idle ]]; then
  held=$((peak_kb - first_kb))
  ((held <= idle)) || fail "the server held $held KB more than when it started (bound $idle KB) at some sample of $calls requests"
fi
if [[ -n $peak ]]; then
  ((peak_now <= peak)) || fail "the server's peak was $peak_now KB (bound $peak KB) over $calls requests"
fi
if [[ -n $bound ]]; then
  grew=$((last_kb - ${warm_kb:-$first_kb}))
  ((grew <= bound)) || fail "private memory grew by $grew KB after warm-up (bound $bound KB) over $calls requests"
fi
