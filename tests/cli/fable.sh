#!/usr/bin/env bash
# Fable's own weekly allowance: only Fable responses count toward it, it has
# its own budget, and the hook enforces that budget like the others.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

app="$sandbox/work/app" docs="$sandbox/work/docs"
transcript "$app" s1 msg_1 30 3000 claude-fable-5-2 >/dev/null
transcript "$app" s1 msg_2 20 9000 claude-opus-5-5 >/dev/null
transcript "$docs" s2 msg_3 10 1000 claude-fable-5-2 >/dev/null

# Omarchy's record: the plan's weekly limit and Fable's allowance.
reset="$(date -u -d '+3 days' +%Y-%m-%dT%H:%M:%SZ)"
jq -n --argjson at "$(($(date +%s) * 1000))" --arg reset "$reset" \
  '{limitsFetchedAt:$at, limits:[{label:"Weekly (7-day)", percent:0.40, resetsAt:$reset},
                                 {label:"Fable Weekly", percent:0.60, resetsAt:$reset}]}' >"$ALLOT_OMARCHY_USAGE"

status="$(allot status --all --json)"
expect "fable reading" "$(jq -r .fable.percent <<<"$status")" 60
app_fable="$(jq -r --arg p "${app##*/}" '.projects[] | select(.path == $p) | .fable' <<<"$status")"
expect "only fable tokens" "$(jq -r .tokens.output <<<"$app_fable")" 3000
# Cost units: 100 in + 5x3000 out + 0.1x10000 cache read = 16100 against 6100.
expect "split by fable cost" "$(jq -r .percent <<<"$app_fable")" 43.51
expect "docs share" "$(jq -r --arg p "${docs##*/}" '.projects[] | select(.path == $p) | .fable.percent' <<<"$status")" 16.49

allot budget set "$app" --fable 30 --json >"$sandbox/out"
expect "fable budget" "$(jq -r .fable "$sandbox/out")" 30
out="$(jq -nc --arg p "$app" '{cwd:$p, prompt:"hi"}' | allot hook)"
expect "over fable blocks" "$(jq -r .decision <<<"$out")" block
[[ $(jq -r .reason <<<"$out") == *"Fable weekly"* ]] || fail "block doesn't name the Fable allowance: $out"
expect "weekly fine" "$(allot status "$app" --json | jq -r .project.weekly.state)" none
