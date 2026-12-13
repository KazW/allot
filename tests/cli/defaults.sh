#!/usr/bin/env bash
# An unset window share follows the weekly one: a weekly-only budget holds in
# the 5-hour and Fable windows too, an explicit share wins, and clearing it
# goes back to following.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

app="$sandbox/work/app"
file="$(transcript "$app" s1 msg_1 30 3000 claude-fable-5-2)"
transcript "$app" s1 msg_2 20 3000 claude-opus-5-5 >/dev/null
hook_input() { jq -nc --arg p "$app" --arg t "$file" '{session_id:"s1", transcript_path:$t, cwd:$p, hook_event_name:"UserPromptSubmit", prompt:"hi"}'; }
# The status line input Claude Code sends, with the 5-hour window ending in two hours.
statusline_json() {
  jq -nc --arg p "$app" --arg t "$file" --argjson w "$1" --argjson s "$2" --argjson soon "$(($(date +%s) + 7200))" \
    --argjson later "$(($(date +%s) + 259200))" \
    '{session_id:"s1", transcript_path:$t, cwd:$p, workspace:{current_dir:$p, project_dir:$p},
      rate_limits:{five_hour:{used_percentage:$s, resets_at:$soon}, seven_day:{used_percentage:$w, resets_at:$later}}}'
}
# Weekly use 10%, the 5-hour window at 30%, Fable's allowance at 40%.
readings() {
  local reset
  reset="$(date -u -d '+3 days' +%Y-%m-%dT%H:%M:%SZ)"
  jq -n --argjson at "$(($(date +%s) * 1000))" --arg reset "$reset" \
    '{limitsFetchedAt:$at, limits:[{label:"Weekly (7-day)", percent:0.10, resetsAt:$reset},
                                   {label:"Fable Weekly", percent:0.40, resetsAt:$reset}]}' >"$ALLOT_OMARCHY_USAGE"
  statusline_json 10 30 | allot statusline >/dev/null
  (cd "$app" && allot status --json >/dev/null)  # takes Omarchy's record, as the daemon does
}
readings

# A weekly budget of 20% is not over in the weekly window, but the 5-hour window (30%) and Fable (40%) follow it.
allot budget set "$app" --weekly 20 --json >"$sandbox/out"
expect "weekly" "$(jq -r .weekly "$sandbox/out")" 20
expect "session shows the followed share" "$(jq -r .session "$sandbox/out")" 20
expect "fable shows the followed share" "$(jq -r .fable "$sandbox/out")" 20
expect "weekly is explicit" "$(jq -r .shares.weekly.source "$sandbox/out")" explicit
expect "session follows" "$(jq -r .shares.session.source "$sandbox/out")" follows
expect "session follows weekly" "$(jq -r .shares.session.follows "$sandbox/out")" weekly
expect "fable follows" "$(jq -r .shares.fable.source "$sandbox/out")" follows
expect "file stores only the explicit share" "$(jq -c --arg p "${app##*/}" '.projects[$p]' "$ALLOT_CONFIG_DIR/budgets.json")" '{"weekly":20}'
text="$(allot budget list)"
[[ $text == *"session 20.0% (follows weekly)"* && $text == *"fable 20.0% (follows weekly)"* ]] || fail "list doesn't say what follows: $text"
[[ $text == *"weekly 20.0%  "* && $text != *"weekly 20.0% (follows"* ]] || fail "list marks the explicit weekly share: $text"
expect "list json, explicit" "$(allot budget list --json | jq -c --arg p "${app##*/}" '.projects[$p]')" '{"weekly":20}'
expect "list json, effective" "$(allot budget list --json | jq -r --arg p "${app##*/}" '.shares[$p].fable | "\(.percent) \(.source) \(.follows)"')" "20 follows weekly"

# The hook, the status line and the MCP server all use the followed shares.
out="$(hook_input | allot hook)"
expect "hook blocks" "$(jq -r .decision <<<"$out")" block
[[ $(jq -r .reason <<<"$out") == *"5-hour"* && $(jq -r .reason <<<"$out") == *"Fable"* ]] || fail "block doesn't name both followed windows: $out"
status="$(cd "$app" && allot status --json)"
expect "session state" "$(jq -r .project.session.state <<<"$status")" over
expect "session budget" "$(jq -r .project.session.budget <<<"$status")" 20
expect "session source" "$(jq -r .project.session.budgetSource <<<"$status")" follows
expect "weekly source" "$(jq -r .project.weekly.budgetSource <<<"$status")" explicit
expect "weekly state" "$(jq -r .project.weekly.state <<<"$status")" ok
line="$(statusline_json 10 30 | allot statusline)"
[[ $line == *"/20.0%"*"5h"* || $line == *"/20%"*"5h"* ]] || fail "status line doesn't show the followed 5-hour budget: $line"
mcp="$(cd "$app" && printf '%s\n' '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"budget_status","arguments":{}}}' | allot mcp)"
expect "mcp session budget" "$(jq -r .result.structuredContent.project.session.budget <<<"$mcp")" 20
expect "mcp session state" "$(jq -r .result.structuredContent.project.session.state <<<"$mcp")" over
expect "mcp fable state" "$(jq -r .result.structuredContent.project.fable.state <<<"$mcp")" over
expect "mcp state" "$(jq -r .result.structuredContent.state <<<"$mcp")" over

# An explicit share wins over the weekly one, even above it.
allot budget set "$app" --session 90 --fable 90 >/dev/null
expect "explicit session wins" "$(allot status "$app" --json | jq -r .project.session.state)" ok
expect "explicit session is explicit" "$(allot status "$app" --json | jq -r .project.session.budgetSource)" explicit
expect "explicit shares don't block" "$(hook_input | allot hook)" ""

# Setting a share to the weekly value keeps it explicit.
allot budget set "$app" --session 20 --json >"$sandbox/out"
expect "same value stays explicit" "$(jq -r .shares.session.source "$sandbox/out")" explicit
expect "same value is stored" "$(jq -r --arg p "${app##*/}" '.projects[$p].session' "$ALLOT_CONFIG_DIR/budgets.json")" 20

# Clearing one share goes back to following; the others stay.
allot budget set "$app" --session clear --json >"$sandbox/out"
expect "cleared session follows" "$(jq -r .shares.session.source "$sandbox/out")" follows
expect "cleared session is the weekly share" "$(jq -r .session "$sandbox/out")" 20
expect "fable stays explicit" "$(jq -r .shares.fable.source "$sandbox/out")" explicit
expect "cleared is not stored" "$(jq -c --arg p "${app##*/}" '.projects[$p]' "$ALLOT_CONFIG_DIR/budgets.json")" '{"fable":90,"weekly":20}'
expect "hook blocks on the followed share again" "$(hook_input | allot hook | jq -r .decision)" block
allot budget set "$app" --window fable=clear >/dev/null
expect "window syntax clears too" "$(jq -c --arg p "${app##*/}" '.projects[$p]' "$ALLOT_CONFIG_DIR/budgets.json")" '{"weekly":20}'
if allot budget set "$app" --session nonsense 2>/dev/null; then fail "accepted a share that isn't a number"; fi

# Without a weekly share there is nothing to follow.
allot budget set "$app" --session 90 --weekly clear >/dev/null
expect "no weekly, no fable budget" "$(allot status "$app" --json | jq -r .project.fable.budget)" null

# On a merge target with no budget of its own, clearing a share acts on the
# budget that governs it (the merged project's), and the target then holds that
# budget without the cleared share.
old="$sandbox/work/old" target="$sandbox/work/target"
transcript "$old" s2 msg_9 10 100 >/dev/null
transcript "$target" s3 msg_8 10 100 >/dev/null
allot budget clear "$app" >/dev/null
allot budget set "$old" --weekly 25 --session 40 >/dev/null
allot project merge "$old" "$target" >/dev/null
allot budget set "$target" --session clear --json >"$sandbox/out"
expect "donor's share is cleared in what applies" "$(jq -r .shares.session.source "$sandbox/out")" follows
expect "it follows the governing weekly share" "$(jq -r .session "$sandbox/out")" 25
expect "target holds the governing budget minus the share" "$(jq -c --arg p "${target##*/}" '.projects[$p]' "$ALLOT_CONFIG_DIR/budgets.json")" '{"weekly":25}'
expect "the merged project's own budget is kept" "$(jq -c --arg p "${old##*/}" '.projects[$p]' "$ALLOT_CONFIG_DIR/budgets.json")" '{"session":40,"weekly":25}'
