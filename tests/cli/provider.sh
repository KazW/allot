#!/usr/bin/env bash
# Commands that act on one provider take --provider ID. Claude is the default,
# so naming it changes nothing, an unknown id is refused, and reports say whose
# they are.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

app="$sandbox/work/app"
transcript "$app" s1 msg_1 30 3000 >/dev/null
cd "$app"

# Rolling windows start a second later each second, so those times aren't compared.
stable='walk(if type == "object" then del(.generatedAt, .start, .lastActive) else . end)'
plain="$(allot status --json)"
expect "the report names its provider" "$(jq -r .provider <<<"$plain")" claude
named="$(allot status --provider claude --json)"
expect "naming the default changes nothing" "$(jq "$stable" <<<"$named")" "$(jq "$stable" <<<"$plain")"
placed="$(allot status --json --provider claude)"
expect "the flag may follow other options" "$(jq "$stable" <<<"$placed")" "$(jq "$stable" <<<"$plain")"
expect "the week report names its provider" "$(allot status --week 0 --json | jq -r .provider)" claude

for command in "status" "budget list" "reserve list" "project list" "scan" "accounts" "calibration"; do
  # shellcheck disable=SC2086 # the command is words
  allot $command --provider claude --json >/dev/null || fail "$command --provider claude failed"
done

# An unknown or missing id is refused, in JSON when asked.
if allot status --provider nonesuch --json >"$sandbox/out" 2>"$sandbox/err"; then fail "an unknown provider was accepted"; fi
expect "the error says which ids there are" "$(jq -r .error "$sandbox/out")" \
  "--provider takes claude; not nonesuch"
if allot budget list --provider >/dev/null 2>&1; then fail "a missing provider id was accepted"; fi
# An option after --provider is not its id, so --json still shapes the error.
if allot status --provider --json >"$sandbox/out" 2>/dev/null; then fail "a missing provider id was accepted"; fi
expect "a missing id is reported in JSON" "$(jq -r .ok "$sandbox/out")" false

# The MCP server takes it too.
call='{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"usage_report","arguments":{}}}'
expect "mcp report names its provider" \
  "$(printf '%s\n' "$call" | allot mcp --provider claude | jq -r '.result.structuredContent.provider')" claude

# `providers` lists what is on offer (only the default in the sandbox), with each one's primary window.
expect "providers lists the offered ones" "$(allot providers --json | jq -r '[.providers[].id] | join(",")')" claude
expect "each says its primary window" "$(allot providers --json | jq -r '.providers[0].primary')" weekly
