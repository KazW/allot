#!/usr/bin/env bash
# A past week, from the CLI and the MCP server: the week of an earlier
# response, named by its step back or by a date, with the plan's percentage
# unknown because no reading was taken in it.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

project="$sandbox/work/app"
old=$((10 * 24 * 60))  # ten days ago: last week, whose reset is a day ahead
transcript "$project" s0 msg_old $old 4000 >/dev/null
file="$(transcript "$project" s1 msg_now 30 2000)"
statusline_input "$project" "$file" 20 10 | allot statusline >/dev/null

week="$(allot status --week -1 --json)"
expect "offset" "$(jq -r .offset <<<"$week")" -1
expect "readings of that week" "$(jq -r .known <<<"$week")" false
expect "percent" "$(jq -r .percent <<<"$week")" null
expect "projects" "$(jq -r '.projects | length' <<<"$week")" 1
expect "the project" "$(jq -r '.projects[0].name' <<<"$week")" app
# 100 input + 4000 output + 10000 cache read: only the old response is in last week.
expect "tokens" "$(jq -r .tokens.total <<<"$week")" 14100
expect "tokens of the project" "$(jq -r '.projects[0].tokens.total' <<<"$week")" 14100
expect "token share" "$(jq -r '.projects[0].tokenShare' <<<"$week")" 100
[[ "$(jq -r .note <<<"$week")" == *"isn't known"* ]] || fail "the note doesn't say the percentage is unknown"

# A date inside that week names the same week.
dated="$(allot status --week "$(date -d "-${old} minutes" +%F)" --json)"
expect "week by date" "$(jq -r .start <<<"$dated")" "$(jq -r .start <<<"$week")"

text="$(allot status --week -1)"
[[ $text == *"isn't known for this week"* ]] || fail "the text doesn't say the percentage is unknown: $text"
[[ $text == *"of tokens"* ]] || fail "the text shows no token share: $text"

# This week is the usual report.
expect "week 0 is this week" "$(allot status --week 0 --json | jq -r 'has("week") or has("offset")')" false
allot status --week 1 --json >/dev/null 2>&1 && fail "a week ahead was accepted"
allot status --week nonsense >/dev/null 2>&1 && fail "a bad week was accepted"

responses="$(cd "$project" && printf '%s\n' \
  '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"usage_report","arguments":{"week":-1}}}' \
  '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"usage_report","arguments":{"week":"'"$(date -d "-${old} minutes" +%F)"'"}}}' \
  '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"usage_report","arguments":{"week":"soon"}}}' \
  | allot mcp)"
by_id() { jq -c --argjson id "$1" 'select(.id == $id)' <<<"$responses"; }
expect "mcp tokens" "$(by_id 1 | jq -r .result.structuredContent.tokens.total)" 14100
expect "mcp by date" "$(by_id 2 | jq -r .result.structuredContent.start)" "$(jq -r .start <<<"$week")"
expect "mcp bad week" "$(by_id 3 | jq -r .result.isError)" true
