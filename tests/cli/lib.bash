# Shared by tests/cli/*.sh: a throwaway HOME with its own Claude Code and
# allot directories, so the real binary never touches the user's data.
# shellcheck shell=bash

set -euo pipefail

: "${ALLOT_BIN:?run through mise run test-cli}"

sandbox="$(mktemp -d)"
trap 'rm -rf "$sandbox"' EXIT

export HOME="$sandbox/home"
export XDG_STATE_HOME="$HOME/.local/state" XDG_CONFIG_HOME="$HOME/.config"
export ALLOT_CLAUDE_DIR="$HOME/.claude"
export ALLOT_STATE_DIR="$XDG_STATE_HOME/allot"
export ALLOT_CONFIG_DIR="$XDG_CONFIG_HOME/allot"
export ALLOT_OMARCHY_USAGE="$sandbox/omarchy-claude.json"
export ALLOT_CLAUDE_BIN="$sandbox/no-claude"
mkdir -p "$ALLOT_CLAUDE_DIR/projects" "$sandbox/work"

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
    --argjson reset "$(($(date +%s) + 86400))" \
    '{session_id:"s1", transcript_path:$t, cwd:$p, workspace:{current_dir:$p, project_dir:$p},
      rate_limits:{five_hour:{used_percentage:$s, resets_at:$reset}, seven_day:{used_percentage:$w, resets_at:$reset}}}'
}
