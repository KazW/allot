#!/usr/bin/env bash
# The MCP server over stdio: the handshake, the tools, and the skill.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

project="$sandbox/work/app"
file="$(transcript "$project" s1 msg_1 30 4000)"
statusline_input "$project" "$file" 20 10 | allot statusline >/dev/null
allot budget set "$project" --weekly 30 >/dev/null

responses="$(cd "$project" && printf '%s\n' \
  '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"test","version":"1"}}}' \
  '{"jsonrpc":"2.0","method":"notifications/initialized"}' \
  '{"jsonrpc":"2.0","id":2,"method":"server/discover","params":{}}' \
  '{"jsonrpc":"2.0","id":3,"method":"tools/list"}' \
  '{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"budget_status","arguments":{}}}' \
  '{"jsonrpc":"2.0","id":5,"method":"skills/list","params":{}}' \
  '{"jsonrpc":"2.0","id":6,"method":"resources/read","params":{"uri":"skill://budget/SKILL.md"}}' \
  | allot mcp)"

expect "one response per request" "$(wc -l <<<"$responses")" 6
by_id() { jq -c --argjson id "$1" 'select(.id == $id)' <<<"$responses"; }
expect "protocol" "$(by_id 1 | jq -r .result.protocolVersion)" 2025-11-25
expect "skills extension" "$(by_id 2 | jq -r '.result.capabilities.extensions | has("io.modelcontextprotocol/skills")')" true
expect "tools" "$(by_id 3 | jq -r '[.result.tools[].name] | join(",")')" budget_status,usage_report
expect "status in cwd" "$(by_id 4 | jq -r .result.structuredContent.project.name)" app
expect "status state" "$(by_id 4 | jq -r .result.structuredContent.state)" ok
expect "remaining" "$(by_id 4 | jq -r .result.structuredContent.remaining)" 10
expect "skill" "$(by_id 5 | jq -r '.result.skills[0].frontmatter.name')" budget
skill="$(by_id 6 | jq -r '.result.contents[0].text')"
digest="sha256:$(printf '%s' "$skill" | sha256sum | cut -d' ' -f1)"
listed="$(by_id 5 | jq -r '.result.skills[0].resources[0].digest')"
# printf drops the trailing newline the file has; compare against both forms.
[[ $listed == "$digest" || $listed == "sha256:$(printf '%s\n' "$skill" | sha256sum | cut -d' ' -f1)" ]] || fail "digest mismatch"

# The skill is a template over the provider's windows: all filled in, none missing.
[[ $skill != *@[A-Z]*@* ]] || fail "skill has an unfilled placeholder"
for field in weekly.percent session.budget fable.percent; do
  [[ $skill == *"$field"* ]] || fail "skill doesn't name $field"
done

# budget_status says which rule applies: here the plan's reserve.
transcript "$project" s1 msg_2 20 100 >/dev/null
statusline_input "$project" "$file" 93 10 | allot statusline >/dev/null
echo '{"projects":{},"reserve":{"weekly":10}}' >"$ALLOT_CONFIG_DIR/budgets.json"
fresh="$sandbox/work/fresh"
mkdir -p "$fresh"
status_in() {
  (cd "$1" && printf '%s\n' \
    '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"budget_status","arguments":{}}}' | allot mcp) |
    jq -c .result.structuredContent
}
reserve="$(status_in "$project")"
expect "reserve state" "$(jq -r .state <<<"$reserve")" over
expect "reserve blocks" "$(jq -r .blocked <<<"$reserve")" true
expect "reserve rule" "$(jq -r '.rules[0].rule' <<<"$reserve")" reserve
expect "plan reserve" "$(jq -r .plan.weekly.reserve <<<"$reserve")" 10
expect "a folder without usage is blocked too" "$(status_in "$fresh" | jq -r .blocked)" true
echo '{"projects":{},"default":{"weekly":15}}' >"$ALLOT_CONFIG_DIR/budgets.json"
dflt="$(status_in "$project")"
expect "default rule" "$(jq -r '.rules[0].rule' <<<"$dflt")" default
expect "default kind" "$(jq -r .project.weekly.budgetKind <<<"$dflt")" default
expect "default for an unused folder" "$(status_in "$fresh" | jq -r .project.weekly.budget)" 15
