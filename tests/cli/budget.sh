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

# The generic form names the window id, the same as the per-window flag does.
allot budget set "$project" --window weekly=15 --window fable=5 --json >"$sandbox/out"
expect "window weekly" "$(jq -r .weekly "$sandbox/out")" 15
expect "window fable" "$(jq -r .fable "$sandbox/out")" 5
allot budget set "$project" --fable 7 --json >"$sandbox/out"
expect "fable flag" "$(jq -r .fable "$sandbox/out")" 7
expect "old file format" "$(jq -c --arg p "$project" '.projects[$p]' "$ALLOT_CONFIG_DIR/budgets.json")" '{"fable":7,"weekly":15}'
if allot budget set "$project" --window nonsense=5 2>/dev/null; then fail "accepted an unknown window"; fi
if allot budget set "$project" --window weekly 2>/dev/null; then fail "accepted a window without a share"; fi
allot budget clear "$project" >/dev/null

# An option without its value is refused before anything is saved.
allot budget set "$project" --weekly 20 >/dev/null
if allot budget set "$project" --session 5 --window 2>/dev/null; then fail "accepted a trailing --window"; fi
expect "nothing saved by the refused edit" "$(allot budget list --json | jq -r --arg p "$project" '.projects[$p].session')" null
if allot budget set "$project" --weekly 25 --window fable 2>/dev/null; then fail "accepted --window without ="; fi
expect "weekly unchanged" "$(allot budget list --json | jq -r --arg p "$project" '.projects[$p].weekly')" 20
allot budget clear "$project" >/dev/null
