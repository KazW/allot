#!/usr/bin/env bash
# Budgets: set, list, clear, and the errors agents see.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

project="$sandbox/work/app"
allot budget set "$project" --weekly 25 --session 40 --json >"$sandbox/out"
expect "set weekly" "$(jq -r .weekly "$sandbox/out")" 25
expect "set session" "$(jq -r .session "$sandbox/out")" 40
expect "file written" "$(jq -r --arg p "$project" '.projects[$p].weekly' "$ALLOT_CONFIG_DIR/budgets.json")" 25

allot budget set "$project" --session 10 >/dev/null
expect "weekly kept" "$(allot budget list --json | jq -r --arg p "$project" '.projects[$p].weekly')" 25
expect "session changed" "$(allot budget list --json | jq -r --arg p "$project" '.projects[$p].session')" 10

if allot budget set "$project" --weekly 140 2>"$sandbox/err" >/dev/null; then fail "accepted 140%"; fi
grep -q "at most 100" "$sandbox/err" || fail "no reason for refusing 140%"
if allot budget set "$project" 2>/dev/null; then fail "accepted no window"; fi

allot budget clear "$project" >/dev/null
expect "cleared" "$(allot budget list --json | jq -c .projects)" "{}"
