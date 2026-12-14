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

# The default budget holds a project that has none of its own, and says so.
cfg="$ALLOT_CONFIG_DIR/budgets.json"
mkdir -p "$ALLOT_CONFIG_DIR"
echo '{"projects":{},"default":{"weekly":15}}' >"$cfg"
out="$(hook_input | allot hook)"
expect "default blocks" "$(jq -r .decision <<<"$out")" block
reason="$(jq -r .reason <<<"$out")"
[[ $reason == *"default budget"* ]] || fail "block doesn't name the default budget: $reason"
[[ $reason == *"allot budget default"* ]] || fail "block doesn't say how to change the default: $reason"
[[ $reason == *"allot budget set"* ]] || fail "block doesn't say how to give the project its own: $reason"
# An own budget is unaffected by the default.
echo '{"projects":{"'"$project"'":{"weekly":50}},"default":{"weekly":15}}' >"$cfg"
expect "own budget wins over the default" "$(hook_input | allot hook)" ""
# A new folder is held from its first prompt, but is under the default at 0%.
fresh="$sandbox/work/fresh"
mkdir -p "$fresh"
echo '{"projects":{},"default":{"weekly":15}}' >"$cfg"
expect "a new folder under the default passes" "$(jq -nc --arg p "$fresh" '{cwd:$p, prompt:"hi"}' | allot hook)" ""
status="$(cd "$fresh" && allot status --json)"
expect "the new folder has the default budget" "$(jq -r .project.weekly.budget <<<"$status")" 15
expect "and says it is the default" "$(jq -r .project.weekly.budgetKind <<<"$status")" default

# The reserve: nothing happens until the plan reaches 100% minus it...
infra="$sandbox/work/infra"
mkdir -p "$infra"
echo '{"projects":{},"reserve":{"weekly":10},"reserveUsers":["'"$infra"'"]}' >"$cfg"
expect "below the reserve line" "$(hook_input | allot hook)" ""
# ...near it, a note...
# (a reading is dated by the response it came with, so each level follows a new one)
transcript "$project" s1 msg_2 20 100 >/dev/null
statusline_input "$project" "$file" 87 10 | allot statusline >/dev/null
out="$(hook_input | allot hook)"
[[ $(jq -r .hookSpecificOutput.additionalContext <<<"$out") == *"near its reserve"* ]] || fail "no near-reserve note: $out"
# ...and past it every project is blocked, a new folder included, except reserve users.
transcript "$project" s1 msg_3 10 100 >/dev/null
statusline_input "$project" "$file" 93 10 | allot statusline >/dev/null
out="$(hook_input | allot hook)"
expect "reserve blocks" "$(jq -r .decision <<<"$out")" block
reason="$(jq -r .reason <<<"$out")"
[[ $reason == *"reserve is reached"* && $reason == *"isn't a reserve user"* ]] || fail "block doesn't say it is the reserve: $reason"
[[ $reason == *"allot reserve allow ${project##*/}"* ]] || fail "block doesn't say how to allow the project: $reason"
expect "a new folder is blocked by the reserve" "$(jq -nc --arg p "$fresh" '{cwd:$p, prompt:"hi"}' | allot hook | jq -r .decision)" block
expect "a reserve user goes on" "$(jq -nc --arg p "$infra" '{cwd:$p, prompt:"hi"}' | allot hook)" ""
# A budget over its limit and the reserve are both said.
echo '{"projects":{"'"$project"'":{"weekly":5}},"reserve":{"weekly":10}}' >"$cfg"
reason="$(hook_input | allot hook | jq -r .reason)"
[[ $reason == *"over its budget"* && $reason == *"reserve is reached"* ]] || fail "both rules aren't named: $reason"
# Taking the reserve away lifts the block.
echo '{"projects":{}}' >"$cfg"
expect "no reserve, no block" "$(hook_input | allot hook)" ""
