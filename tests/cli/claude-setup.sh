#!/usr/bin/env bash
# allot claude setup/remove: registers everything, keeps the user's own
# settings, refuses to clobber another status line, and undoes cleanly.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

# A fake claude CLI that records `mcp add/remove` the way the real one does.
cat >"$sandbox/claude" <<'FAKE'
#!/usr/bin/env bash
state="${CLAUDE_CONFIG_DIR:-$ALLOT_CLAUDE_DIR}/.claude.json"
[[ -f $state ]] || echo '{}' >"$state"
case "$1 $2" in
  "mcp add") jq --arg n "$5" '.mcpServers[$n] = {type:"stdio", command:"allot", args:["mcp"]}' "$state" >"$state.new" ;;
  "mcp remove") jq --arg n "$5" 'del(.mcpServers[$n])' "$state" >"$state.new" ;;
  *) exit 2 ;;
esac
mv "$state.new" "$state"
FAKE
chmod +x "$sandbox/claude"
export ALLOT_CLAUDE_BIN="$sandbox/claude"

settings="$ALLOT_CLAUDE_DIR/settings.json"
echo '{"model":"opus","hooks":{"PreToolUse":[{"matcher":"Bash","hooks":[{"type":"command","command":"guard"}]}]}}' >"$settings"

if allot claude status >/dev/null; then fail "status said connected before setup"; fi
allot claude setup >/dev/null
allot claude status >/dev/null || fail "not connected after setup"
expect "own settings kept" "$(jq -r .model "$settings")" opus
expect "own hook kept" "$(jq -r '.hooks.PreToolUse[0].hooks[0].command' "$settings")" guard
[[ $(jq -r '.hooks.UserPromptSubmit[0].hooks[0].command' "$settings") == *"allot hook" ]] || fail "hook missing"
[[ $(jq -r .statusLine.command "$settings") == *"allot statusline" ]] || fail "status line missing"
expect "backup of the original" "$(jq -r .model "$settings.allot-backup")" opus
expect "idempotent" "$(allot claude setup)" "Already done."

allot claude remove >/dev/null
expect "hook removed" "$(jq -r '.hooks.UserPromptSubmit // "gone"' "$settings")" gone
expect "status line removed" "$(jq -r '.statusLine // "gone"' "$settings")" gone
expect "own hook still there" "$(jq -r '.hooks.PreToolUse[0].hooks[0].command' "$settings")" guard
expect "mcp removed" "$(jq -r '.mcpServers.allot // "gone"' "$ALLOT_CLAUDE_DIR/.claude.json")" gone

jq '.statusLine = {type:"command", command:"my-line"}' "$settings" >"$settings.new" && mv "$settings.new" "$settings"
if allot claude setup 2>"$sandbox/err" >/dev/null; then fail "replaced another status line unasked"; fi
grep -q -- "--replace-statusline" "$sandbox/err" || fail "refusal doesn't say how to proceed"
allot claude setup --replace-statusline >/dev/null
[[ $(jq -r .statusLine.command "$settings") == *"allot statusline" ]] || fail "--replace-statusline didn't"

# A second account (Omarchy's switcher) gets its own registration, because
# user-scope MCP servers live in each account's .claude.json.
work="$sandbox/work-account"
mkdir -p "$work"
export ALLOT_ACCOUNTS="$sandbox/accounts.json"
jq -n --arg home "$work" '{active:"main", accounts:[{id:"main", label:"Main", home:"", primary:true},
                                                    {id:"work", label:"Work", home:$home}]}' >"$ALLOT_ACCOUNTS"
if allot claude status >/dev/null; then fail "connected before the work account was registered"; fi
allot claude setup | grep -c "every Work session" >/dev/null || fail "work account not registered"
expect "work registered" "$(jq -r '.mcpServers | has("allot")' "$work/.claude.json")" true
allot claude status >/dev/null || fail "not connected with both accounts registered"

