#!/usr/bin/env bash
# The UserPromptSubmit hook: silent under budget, a nudge near it, a block over it.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

project="$sandbox/work/app"
file="$(transcript "$project" s1 msg_1 30 4000)"
statusline_input "$project" "$file" 20 10 | allot statusline >/dev/null
hook_input() { jq -nc --arg p "$project" --arg t "$file" '{session_id:"s1", transcript_path:$t, cwd:$p, hook_event_name:"UserPromptSubmit", prompt:"hi"}'; }

expect "no budget, no output" "$(hook_input | allot hook)" ""

allot budget set "$project" --weekly 22 >/dev/null
out="$(hook_input | allot hook)"
expect "near adds context" "$(jq -r .hookSpecificOutput.hookEventName <<<"$out")" UserPromptSubmit
[[ $(jq -r .hookSpecificOutput.additionalContext <<<"$out") == *"near its budget"* ]] || fail "no near note: $out"

allot budget set "$project" --weekly 15 >/dev/null
out="$(hook_input | allot hook)"
expect "over blocks" "$(jq -r .decision <<<"$out")" block
[[ $(jq -r .reason <<<"$out") == *"allot budget set"* ]] || fail "block doesn't say how to raise it: $out"

# A subdirectory of the project is the project.
out="$(jq -nc --arg p "$project/src" '{cwd:$p, prompt:"hi"}' | allot hook)"
expect "subdirectory blocked" "$(jq -r .decision <<<"$out")" block

# allot failing must never stop someone's work.
expect "garbage passes" "$(echo '{' | allot hook; echo "exit $?")" "exit 0"
