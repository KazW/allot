# Shared by tests/cli/*.sh: a throwaway sandbox (tests/sandbox.bash), so the
# real binary never touches the user's data.
# shellcheck shell=bash

set -euo pipefail

: "${ALLOT_BIN:?run through mise run test-cli}"

sandbox="$(mktemp -d)"
trap 'rm -rf "$sandbox"' EXIT

# shellcheck source=tests/sandbox.bash
source "$(dirname "${BASH_SOURCE[0]}")/../sandbox.bash"
sandbox_setup "$sandbox"
# Where a budgets file is written by hand, for allot to take in.
mkdir -p "$ALLOT_CONFIG_DIR"

allot() { "$ALLOT_BIN" "$@"; }

fail() {
  echo "  $*" >&2
  exit 1
}

# expect <description> <actual> <expected>
expect() {
  [[ $2 == "$3" ]] || fail "$1: expected '$3', got '$2'"
}

# Exercise each hub URL entry point with the same untrusted input. The
# callback takes a URL and requests JSON so both diagnostic streams are checked.
check_hub_url_errors() {
  local unsafe rc
  for unsafe in 'http://127.0.0.1:80@hub.example?PRIVATE_MARKER' \
    'http://user:PRIVATE_MARKER@hub.example' 'http://hub.example/PRIVATE_MARKER' \
    'http://hub.example?token=PRIVATE_MARKER' 'http://hub.example#PRIVATE_MARKER' \
    $'http://hub.example\nPRIVATE_MARKER' 'http://hub.example:PRIVATE_MARKER'; do
    rc=0; "$1" "$unsafe" >"$sandbox/out" 2>"$sandbox/err" || rc=$?
    expect "unsafe hub URL" "$rc" 2
    jq -e '.ok == false and (.error | contains("https://"))' "$sandbox/out" >/dev/null || fail "no JSON error"
    if grep -Fq PRIVATE_MARKER "$sandbox/out" "$sandbox/err"; then fail "hub URL leaked in diagnostics"; fi
  done
}

# A timestamp minutes ago, as Claude Code writes them.
ago() { date -u -d "-$1 minutes" +%Y-%m-%dT%H:%M:%S.000Z; }

# transcript <project dir> <session> <message id> <minutes ago> <output tokens> [model]
transcript() {
  local project="$1" session="$2" id="$3" minutes="$4" output="$5" model="${6:-claude-opus-5-5}"
  local folder="$ALLOT_CLAUDE_DIR/projects/${project//\//-}"
  mkdir -p "$folder" "$project"
  jq -nc --arg id "$id" --arg ts "$(ago "$minutes")" --arg cwd "$project" --arg s "$session" --argjson out "$output" --arg model "$model" \
    '{type:"assistant", timestamp:$ts, sessionId:$s, cwd:$cwd,
      message:{id:$id, model:$model,
               usage:{input_tokens:100, output_tokens:$out, cache_read_input_tokens:10000, cache_creation_input_tokens:0}}}' \
    >>"$folder/$session.jsonl"
  echo "$folder/$session.jsonl"
}

# The JSON Claude Code pipes to a status line command.
statusline_input() {
  local project="$1" transcript="$2" weekly="$3" session="$4"
  jq -nc --arg p "$project" --arg t "$transcript" --argjson w "$weekly" --argjson s "$session" \
    --argjson soon "$(($(date +%s) + 7200))" --argjson later "$(($(date +%s) + 86400))" \
    '{session_id:"s1", transcript_path:$t, cwd:$p, workspace:{current_dir:$p, project_dir:$p},
      rate_limits:{five_hour:{used_percentage:$s, resets_at:$soon}, seven_day:{used_percentage:$w, resets_at:$later}}}'
}

# wait_for_hub <pid> <out file> <err file> [line to wait for] [what]
# Waits up to 20s for a `hub serve` started in the background to print the
# line (default "listening"), and fails at once, with its stderr, if it exits
# first. A sanitizer build on a busy runner can take more than a few seconds.
wait_for_hub() {
  local pid="$1" out="$2" err="$3" line="${4:-listening}" what="${5:-the hub}"
  for _ in $(seq 200); do
    grep -q "$line" "$out" 2>/dev/null && return 0
    kill -0 "$pid" 2>/dev/null || break
    sleep 0.1
  done
  grep -q "$line" "$out" 2>/dev/null && return 0
  if kill -0 "$pid" 2>/dev/null; then
    fail "$what didn't start in 20s: $(cat "$err")"
  fi
  fail "$what exited before it started: $(cat "$err")"
}
