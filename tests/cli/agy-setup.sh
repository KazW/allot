#!/usr/bin/env bash
# allot agy setup/remove: adds allot's hook, MCP server and skill to agy's
# config without touching anyone else's entries, and undoes exactly that. The
# hook blocks only the first PreInvocation of a turn. No real agy runs here:
# its folder is the sandbox's and its binary a stub.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

config="$ALLOT_AGY_DIR/config"
hooks="$config/hooks.json"
servers="$config/mcp_config.json"
skills="$HOME/.agents"
skill="$skills/skills/allot-budget/SKILL.md"
mkdir -p "$ALLOT_AGY_DIR/antigravity-cli" "$config"

# Someone else's entries, including a hook of the same name and a setting
# allot knows nothing about.
cat >"$hooks" <<'J'
{"guard":{"PreToolUse":[{"matcher":"run_command","hooks":[{"type":"command","command":"guard"}]}]},
 "allot":{"SessionStart":[{"type":"command","command":"mine"}],"theme":"dark"}}
J
cat >"$servers" <<'J'
{"mcpServers":{"docs":{"command":"docs-server","args":["--stdio"],"env":{"K":"v"}}},"telemetry":false}
J
cp "$hooks" "$sandbox/hooks.before"
cp "$servers" "$sandbox/servers.before"

if allot agy status >/dev/null; then fail "status said connected before setup"; fi
allot agy setup >"$sandbox/out" || fail "setup failed"
[[ $(wc -l <"$sandbox/out") == 3 ]] || fail "setup doesn't say all three parts: $(cat "$sandbox/out")"
allot agy status >/dev/null || fail "not connected after setup"
expect "status parts" "$(allot agy status --json | jq -c '[.hook, .server, .skill]')" "[true,true,true]"

expect "hook command" "$(jq -r '.allot.PreInvocation[0].command' "$hooks")" "$ALLOT_BIN hook --provider agy"
expect "hook type" "$(jq -r '.allot.PreInvocation[0].type' "$hooks")" command
expect "the guard hook kept" "$(jq -S -c .guard "$hooks")" "$(jq -S -c .guard "$sandbox/hooks.before")"
expect "same-named key's own entries kept" "$(jq -S -c '.allot.SessionStart, .allot.theme' "$hooks" | paste -sd' ')" \
  '[{"command":"mine","type":"command"}] "dark"'
expect "server command" "$(jq -r .mcpServers.allot.command "$servers")" "$ALLOT_BIN"
expect "server args" "$(jq -c .mcpServers.allot.args "$servers")" '["mcp","--provider","agy"]'
expect "server enabled" "$(jq -r .mcpServers.allot.disabled "$servers")" false
expect "other server kept" "$(jq -S -c .mcpServers.docs "$servers")" "$(jq -S -c .mcpServers.docs "$sandbox/servers.before")"
expect "unknown key kept" "$(jq -r .telemetry "$servers")" false
expect "backup of hooks" "$(jq -S -c . "$hooks.allot-backup")" "$(jq -S -c . "$sandbox/hooks.before")"
expect "skill is named for its folder" "$(sed -n 2p "$skill")" "name: allot-budget"
grep -q "Gemini" "$skill" || fail "the skill doesn't name agy's limits"
if grep -q '@[A-Z]*@' "$skill"; then fail "the skill has unfilled placeholders"; fi

expect "idempotent" "$(allot agy setup)" "Already done."
expect "one hook entry" "$(jq '.allot.PreInvocation | length' "$hooks")" 1
expect "one server" "$(jq '.mcpServers | length' "$servers")" 2

allot agy remove >"$sandbox/out" || fail "remove failed"
[[ $(wc -l <"$sandbox/out") == 3 ]] || fail "remove doesn't say all three parts: $(cat "$sandbox/out")"
expect "hooks as before" "$(jq -S -c . "$hooks")" "$(jq -S -c . "$sandbox/hooks.before")"
expect "servers as before" "$(jq -S -c . "$servers")" "$(jq -S -c . "$sandbox/servers.before")"
[[ ! -e $skill && ! -d $skills/skills/allot-budget ]] || fail "the skill is still there"
expect "remove again" "$(allot agy remove)" "Already done."
if allot agy status >/dev/null; then fail "still connected after remove"; fi

# A skill file allot didn't write, or a server it doesn't own, is never replaced,
# and nothing is written when one of the three stops it.
mkdir -p "$skills/skills/allot-budget"
echo "my own skill" >"$skill"
if allot agy setup 2>"$sandbox/err" >/dev/null; then fail "replaced someone's skill"; fi
grep -q "isn't allot's skill" "$sandbox/err" || fail "refusal doesn't say why: $(cat "$sandbox/err")"
expect "nothing was added before refusing" "$(jq -S -c . "$hooks")" "$(jq -S -c . "$sandbox/hooks.before")"
expect "their skill stays" "$(cat "$skill")" "my own skill"
allot agy remove >/dev/null || fail "remove failed beside someone's skill"
expect "their skill survives remove" "$(cat "$skill")" "my own skill"
rm -f "$skill"
jq '.mcpServers.allot = {command:"other", args:["x"]}' "$servers" >"$servers.new" && mv "$servers.new" "$servers"
if allot agy setup 2>"$sandbox/err" >/dev/null; then fail "replaced someone's server"; fi
grep -q "isn't allot's" "$sandbox/err" || fail "refusal doesn't say why: $(cat "$sandbox/err")"
[[ ! -e $skill ]] || fail "the skill was written before the refusal"
expect "their server stays" "$(jq -r .mcpServers.allot.command "$servers")" other
allot agy remove >/dev/null || fail "remove failed beside someone's server"
expect "their server survives remove" "$(jq -r .mcpServers.allot.command "$servers")" other
jq 'del(.mcpServers.allot)' "$servers" >"$servers.new" && mv "$servers.new" "$servers"
echo '{' >"$hooks"
if allot agy setup 2>"$sandbox/err" >/dev/null; then fail "wrote over a hooks file it can't read"; fi
grep -q "isn't readable JSON" "$sandbox/err" || fail "refusal doesn't say why: $(cat "$sandbox/err")"
expect "the file was left alone" "$(cat "$hooks")" "{"

# agy creates mcp_config.json as an empty (0-byte) file when it migrates its
# config. That is an empty object: setup connects, and remove keeps agy's file.
mv -f "$servers.allot-backup" "$sandbox/servers.old-backup"
mv -f "$hooks.allot-backup" "$sandbox/hooks.old-backup"
: >"$servers"
echo '{}' >"$hooks"
allot agy setup >/dev/null || fail "setup failed on an empty config file"
expect "empty file gets the server" "$(jq -r .mcpServers.allot.command "$servers")" "$ALLOT_BIN"
allot agy status >/dev/null || fail "not connected after setup on an empty file"
allot agy remove >/dev/null || fail "remove failed on an empty config file"
[[ -f $servers ]] || fail "remove deleted the config file agy created"
expect "the empty file stays an empty object" "$(jq -c . "$servers")" "{}"
mv "$servers.allot-backup" "$sandbox/servers.empty-backup"
mv "$hooks.allot-backup" "$sandbox/hooks.empty-backup"

# Ownership is the executable and its arguments, not the word allot in them: a
# foreign entry under allot's own key and event, or a server with allot's
# arguments but another command, is neither reported nor removed.
cat >"$hooks" <<'J'
{"allot":{"PreInvocation":[{"type":"command","command":"/opt/allot-audit hook --provider agy"}]}}
J
echo '{"mcpServers":{"allot":{"command":"/opt/other","args":["mcp","--provider","agy"]}}}' >"$servers"
cp "$hooks" "$sandbox/hooks.foreign"
if allot agy status >/dev/null; then fail "a foreign command was taken for allot's"; fi
expect "foreign hook is not the hook" "$(allot agy status --json | jq -c '[.hook, .server]')" "[false,false]"
allot agy remove >/dev/null || fail "remove failed beside foreign entries"
expect "foreign hook survives remove" "$(jq -S -c . "$hooks")" "$(jq -S -c . "$sandbox/hooks.foreign")"
expect "foreign server survives remove" "$(jq -r .mcpServers.allot.command "$servers")" /opt/other
# An mcpServers that is not an object is not overwritten.
echo '{"mcpServers":["mine"]}' >"$servers"
if allot agy setup 2>"$sandbox/err" >/dev/null; then fail "overwrote a non-object mcpServers"; fi
grep -q "isn't an object" "$sandbox/err" || fail "refusal doesn't say why: $(cat "$sandbox/err")"
expect "the array stays" "$(jq -c .mcpServers "$servers")" '["mine"]'
expect "nothing was added before refusing" "$(jq -S -c . "$hooks")" "$(jq -S -c . "$sandbox/hooks.foreign")"
mv "$hooks" "$sandbox/hooks.moved"
mv "$servers" "$sandbox/servers.moved"

# A fresh install: setup creates the files, remove leaves none behind.
rm -f "$hooks" "$hooks.allot-backup" "$servers" "$servers.allot-backup"
allot agy setup >/dev/null || fail "setup on a fresh install failed"
[[ -f $hooks && -f $servers && -f $skill ]] || fail "setup didn't create its three files"
allot agy remove >/dev/null || fail "remove on a fresh install failed"
[[ ! -e $hooks && ! -e $servers && ! -e $skill ]] || fail "remove left files behind"

# The binary's path is quoted for sh -c when it needs it.
mkdir -p "$sandbox/with space"
cp "$ALLOT_BIN" "$sandbox/with space/allot"
"$sandbox/with space/allot" agy setup >/dev/null || fail "setup from a path with a space failed"
expect "quoted command" "$(jq -r '.allot.PreInvocation[0].command' "$hooks")" "'$sandbox/with space/allot' hook --provider agy"
allot agy status >/dev/null || fail "the quoted hook isn't recognised"
allot agy remove >/dev/null

# --- The hook. The plan is nearly spent (95%) and the reserve is 10%, so every
# project is blocked, which makes each call's decision the thing under test.
reset="$(date -u -d '+3 days' +%Y-%m-%dT%H:%M:%SZ)"
cat >"$sandbox/agy" <<SH
#!/bin/sh
cat <<'J'
{"status":"SUCCESS","command":{"name":"usage","data":{"groups":[
 {"name":"Gemini Models","buckets":[
  {"id":"gemini-weekly","window":"weekly","remaining_fraction":0.05,"reset_time":"$reset"}]}]}}}
J
SH
chmod +x "$sandbox/agy"
export ALLOT_AGY_BIN="$sandbox/agy"
ALLOT_TICK_LIMIT=1 "$ALLOT_BIN" daemon 2>"$sandbox/err" || fail "the daemon failed: $(cat "$sandbox/err")"
mkdir -p "$ALLOT_CONFIG_DIR" "$sandbox/work/app"
echo '{"projects":{},"reserve":{"agy.gemini.weekly":10}}' >"$ALLOT_CONFIG_DIR/budgets.json"

# call <conversation> <invocationNum or -> <input> [root conversation]
call() {
  jq -nc --arg c "$1" --arg n "$2" --arg i "$3" --arg r "${4:-}" --arg p "$sandbox/work/app" \
    '{conversationId:$c, workspacePaths:[$p], cwd:$p, hookEventName:"PreInvocation", lastUserInput:$i}
     + (if $n == "-" then {} else {invocationNum:($n|tonumber)} end)
     + (if $r == "" then {} else {rootConversationId:$r} end)' | allot hook --provider agy
}
blocks() { [[ $(jq -r '.terminationBehavior // ""' <<<"$1") == terminate ]]; }
warns() { [[ -n $1 ]] && ! blocks "$1" && [[ -n $(jq -r '.injectSteps[0].systemMessage.systemMessage // ""' <<<"$1") ]]; }

out="$(call c1 1 "do the thing")"
blocks "$out" || fail "the first call of a turn wasn't blocked: $out"
[[ $(jq -r '.injectSteps[0].errorMessage.userMessage' <<<"$out") == "allot: "*"reserve"* ]] || fail "block doesn't say why: $out"
# A block ended the turn with its message, so the calls after it add nothing.
expect "no second message in a blocked turn" "$(call c1 2 "do the thing")" ""
blocks "$(call c1 1 "a new prompt")" || fail "a new prompt is held again"
blocks "$(call c1 0 "a new prompt")" || fail "a counter that went back is a new turn"
expect "same prompt, counter rising, is the same turn" "$(call c1 2 "a new prompt")" ""

# Without invocationNum a note per conversation tells the turns apart.
blocks "$(call c2 - "first prompt")" || fail "no invocationNum: the first call wasn't blocked"
expect "no invocationNum: the same prompt is the same turn" "$(call c2 - "first prompt")" ""
blocks "$(call c2 - "second prompt")" || fail "no invocationNum: a new prompt wasn't blocked"
# A turn that was already running when allot first saw the conversation is
# not stopped: it is warned once.
out="$(call c3 5 "joined mid-turn")"
warns "$out" || fail "a turn seen begin midway should be warned, not blocked: $out"
expect "and warned once" "$(call c3 6 "joined mid-turn")" ""

# A subagent runs inside its parent's turn: it is warned, never stopped.
out="$(call sub1 1 "work" c1)"
warns "$out" || fail "a subagent's first call must not block: $out"

# A call allot could not answer (unreadable budgets) still counts toward its
# turn: here the second prompt began during the failure, so once allot has
# recovered its next call is a later one, warned and not blocked.
echo '{' >"$ALLOT_CONFIG_DIR/budgets.json"
expect "unreadable budgets pass" "$(call c6 - "p1")" ""
expect "and the new prompt too" "$(call c6 - "p2")" ""
echo '{"projects":{},"reserve":{"agy.gemini.weekly":10}}' >"$ALLOT_CONFIG_DIR/budgets.json"
out="$(call c6 - "p2")"
if blocks "$out"; then fail "a turn that began during a failure was blocked once allot recovered: $out"; fi
warns "$out" || fail "that turn should be warned once: $out"

# When the notes can't be kept and invocationNum is missing, nothing is said
# (a later call would look like a first); with invocationNum the notes aren't needed.
mv "$ALLOT_STATE_DIR/agy-turns" "$sandbox/turns.saved"
echo "not a folder" >"$ALLOT_STATE_DIR/agy-turns"
expect "no notes, no invocationNum: silent" "$(call c7 - "go")" ""
blocks "$(call c7 1 "go")" || fail "with invocationNum the first call still blocks without notes"
mv "$ALLOT_STATE_DIR/agy-turns" "$sandbox/turns.file"
mv "$sandbox/turns.saved" "$ALLOT_STATE_DIR/agy-turns"

# A reserve user goes on.
echo '{"projects":{},"reserve":{"agy.gemini.weekly":10},"reserveUsers":["'"$sandbox/work/app"'"]}' >"$ALLOT_CONFIG_DIR/budgets.json"
expect "a reserve user goes on" "$(call c4 1 "go")" ""

# No reserve, no block; and nothing allot can't parse ever stops anyone.
echo '{"projects":{}}' >"$ALLOT_CONFIG_DIR/budgets.json"
expect "no rule, no output" "$(call c5 1 "go")" ""
expect "garbage passes" "$(echo '{' | allot hook --provider agy; echo "exit $?")" "exit 0"
expect "an empty payload passes" "$(echo '{}' | allot hook --provider agy; echo "exit $?")" "exit 0"
