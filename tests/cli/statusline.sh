#!/usr/bin/env bash
# The status line records the plan's readings and shows the project's share.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

project="$sandbox/work/app"
file="$(transcript "$project" s1 msg_1 30 4000)"
allot budget set "$project" --weekly 50 >/dev/null

line="$(statusline_input "$project" "$file" 12.5 30.2 | allot statusline)"
[[ $line == *app* ]] || fail "status line doesn't name the project: $line"
[[ $line == *"12.5%"* ]] || fail "status line doesn't show the plan: $line"

status="$(cd "$project" && allot status --json)"
expect "weekly reading" "$(jq -r .weekly.percent <<<"$status")" 12.5
expect "session reading" "$(jq -r .session.percent <<<"$status")" 30.2
# The only local project gets all of it until the calibration says otherwise.
expect "project share" "$(jq -r .project.weekly.percent <<<"$status")" 12.5
expect "project budget" "$(jq -r .project.weekly.budget <<<"$status")" 50
expect "output tokens" "$(jq -r .project.weekly.tokens.output <<<"$status")" 4000

# Garbage in still prints a line and never fails Claude Code's status bar.
echo "not json" | allot statusline >/dev/null

# The reserve shows: held back, near, reached, and in use by a reserve user.
cfg="$ALLOT_CONFIG_DIR/budgets.json"
echo '{"projects":{},"reserve":{"weekly":10}}' >"$cfg"
transcript "$project" s1 msg_2 25 100 >/dev/null
line="$(statusline_input "$project" "$file" 40 10 | allot statusline)"
[[ $line == *"reserve 10.0%"* ]] || fail "status line doesn't show the reserve: $line"
transcript "$project" s1 msg_3 20 100 >/dev/null
line="$(statusline_input "$project" "$file" 93 10 | allot statusline)"
[[ $line == *"reserve reached"* ]] || fail "status line doesn't show the reserve reached: $line"
echo '{"projects":{},"reserve":{"weekly":10},"reserveUsers":["'"$project"'"]}' >"$cfg"
transcript "$project" s1 msg_4 15 100 >/dev/null
line="$(statusline_input "$project" "$file" 93 10 | allot statusline)"
[[ $line == *"reserve in use"* ]] || fail "status line doesn't show a reserve user: $line"
status="$(cd "$project" && allot status)"
[[ $status == *"Reserve"*"held back above 90.0%"*"reached"* ]] || fail "status doesn't show the reserve: $status"
[[ $status == *"reserve user"* ]] || fail "status doesn't say the project is a reserve user: $status"
