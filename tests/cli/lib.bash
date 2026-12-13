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
