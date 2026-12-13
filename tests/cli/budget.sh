#!/usr/bin/env bash
# Budgets: set, list, clear, and the errors agents see.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

project="$sandbox/work/app"
allot budget set "$project" --weekly 25 --session 40 --json >"$sandbox/out"
expect "set weekly" "$(jq -r .weekly "$sandbox/out")" 25
expect "set session" "$(jq -r .session "$sandbox/out")" 40
expect "file written" "$(jq -r --arg p "${project##*/}" '.projects[$p].weekly' "$ALLOT_CONFIG_DIR/budgets.json")" 25

allot budget set "$project" --session 10 >/dev/null
expect "weekly kept" "$(allot budget list --json | jq -r --arg p "${project##*/}" '.projects[$p].weekly')" 25
expect "session changed" "$(allot budget list --json | jq -r --arg p "${project##*/}" '.projects[$p].session')" 10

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
expect "old file format" "$(jq -c --arg p "${project##*/}" '.projects[$p]' "$ALLOT_CONFIG_DIR/budgets.json")" '{"fable":7,"weekly":15}'
if allot budget set "$project" --window nonsense=5 2>/dev/null; then fail "accepted an unknown window"; fi
if allot budget set "$project" --window weekly 2>/dev/null; then fail "accepted a window without a share"; fi
allot budget clear "$project" >/dev/null

# An option without its value is refused before anything is saved.
allot budget set "$project" --weekly 20 >/dev/null
if allot budget set "$project" --session 5 --window 2>/dev/null; then fail "accepted a trailing --window"; fi
expect "nothing saved by the refused edit" "$(allot budget list --json | jq -r --arg p "${project##*/}" '.projects[$p].session')" null
if allot budget set "$project" --weekly 25 --window fable 2>/dev/null; then fail "accepted --window without ="; fi
expect "weekly unchanged" "$(allot budget list --json | jq -r --arg p "${project##*/}" '.projects[$p].weekly')" 20
allot budget clear "$project" >/dev/null

# A folder with no usage yet can be budgeted, and then shows at 0%.
unused="$sandbox/work/not-started-yet"
allot budget set "$unused" --weekly 12 --json >"$sandbox/out"
expect "unused folder budget" "$(jq -r .weekly "$sandbox/out")" 12
listed="$(allot status --all --json | jq -r --arg p "${unused##*/}" '.projects[] | select(.path == $p) | .weekly.budget')"
expect "unused folder is listed with its budget" "$listed" 12
expect "and the path is stored as given" "$(allot budget list --json | jq -r --arg p "${unused##*/}" '.projects[$p].weekly')" 12
allot budget clear "$unused" >/dev/null

# The default budget: shown, set per window, followed, cleared; old files unchanged.
expect "no default" "$(allot budget default --json | jq -c .default)" null
expect "list has no default key while unset" "$(allot budget list --json | jq -c 'has("default")')" false
allot budget default --weekly 5 --json >"$sandbox/out"
expect "default weekly" "$(jq -r .default.weekly.percent "$sandbox/out")" 5
expect "default session follows weekly" "$(jq -r .default.session.source "$sandbox/out")" follows
expect "file" "$(jq -c .default "$ALLOT_CONFIG_DIR/budgets.json")" '{"weekly":5}'
allot budget default --session 9 >/dev/null
allot budget default --session clear >/dev/null
expect "session back to following" "$(jq -c .default "$ALLOT_CONFIG_DIR/budgets.json")" '{"weekly":5}'
[[ $(allot budget default) == *"default budget"*"weekly 5.0%"* ]] || fail "default isn't shown"
[[ $(allot budget list) == *"default (every project without a budget)"* ]] || fail "list doesn't show the default"
expect "list json" "$(allot budget list --json | jq -r .default.weekly.percent)" 5
if allot budget default --weekly 0 2>/dev/null; then fail "accepted a 0% default"; fi
if allot budget default --weekly 101 2>/dev/null; then fail "accepted a 101% default"; fi
if allot budget default --window nonsense=5 2>/dev/null; then fail "accepted an unknown window"; fi
allot budget default clear >/dev/null
expect "default cleared" "$(jq -c 'has("default")' "$ALLOT_CONFIG_DIR/budgets.json")" false
expect "cleared output" "$(allot budget default)" "no default budget: a project without one is not capped"
