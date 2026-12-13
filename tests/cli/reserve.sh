#!/usr/bin/env bash
# The plan-wide reserve and its users: set, show, allow, clear, and the errors.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

expect "no reserve" "$(allot reserve --json | jq -c .reserve)" null
[[ $(allot reserve) == *"no reserve"* ]] || fail "no note that nothing is reserved"

allot reserve set --weekly 10 --json >"$sandbox/out"
expect "reserve weekly" "$(jq -r .reserve.weekly.percent "$sandbox/out")" 10
expect "session follows" "$(jq -r .reserve.session.source "$sandbox/out")" follows
expect "file" "$(jq -c .reserve <(allot budget export))" '{"weekly":10}'
allot reserve set --session 20 >/dev/null
expect "own session reserve" "$(jq -c .reserve <(allot budget export))" '{"session":20,"weekly":10}'
allot reserve set --session clear >/dev/null
expect "session back to following" "$(jq -c .reserve <(allot budget export))" '{"weekly":10}'
allot reserve set --window fable=5 >/dev/null
expect "generic form" "$(allot reserve --json | jq -r .reserve.fable.percent)" 5
allot reserve set --fable clear >/dev/null

# Holding everything back, or nothing, isn't a reserve.
if allot reserve set --weekly 100 2>"$sandbox/err"; then fail "accepted a 100% reserve"; fi
grep -q "below 100" "$sandbox/err" || fail "no reason for refusing 100%"
if allot reserve set --weekly 0 2>/dev/null; then fail "accepted a 0% reserve"; fi
if allot reserve set 2>/dev/null; then fail "accepted no window"; fi
if allot reserve nonsense 2>/dev/null; then fail "accepted an unknown action"; fi
expect "refused edits change nothing" "$(jq -c .reserve <(allot budget export))" '{"weekly":10}'

# Reserve users: marked by folder, even one with no usage yet.
infra="$sandbox/work/infra"
allot reserve allow "$infra" --json >"$sandbox/out"
expect "allowed" "$(jq -r .reserveUser "$sandbox/out")" true
expect "listed by its key" "$(allot reserve --json | jq -r '.reserveUsers[0]')" infra
[[ $(allot reserve) == *"reserve user  infra"* ]] || fail "text doesn't list the reserve user"
[[ $(allot reserve allow "$infra") == *"may use the plan's reserve"* ]] || fail "allow output"
expect "allowing twice stores one" "$(jq -c .reserveUsers <(allot budget export))" '["infra"]'
if allot reserve allow 2>/dev/null; then fail "accepted allow without a folder"; fi

# A merged project is the target's: the mark is set there.
old="$sandbox/work/old-infra"
allot project merge "$old" "$infra" >/dev/null
if allot reserve allow "$old" 2>"$sandbox/err"; then fail "marked a merged project"; fi
grep -q "merged into" "$sandbox/err" || fail "no reason for refusing a merged project"
allot project unmerge "$old" >/dev/null

allot reserve disallow "$infra" --json >"$sandbox/out"
expect "disallowed" "$(jq -r .reserveUser "$sandbox/out")" false
expect "unlisted" "$(allot reserve --json | jq -c .reserveUsers)" "[]"
allot reserve clear >/dev/null
expect "cleared" "$(jq -c 'has("reserve")' <(allot budget export))" false

# A budgets file is taken into the database and moved aside, read as it was,
# with its projects moved from paths to keys; the new keys leave them alone.
echo '{"projects":{"/p/a":{"weekly":20}}}' >"$ALLOT_CONFIG_DIR/budgets.json"
allot reserve >/dev/null
[[ ! -e $ALLOT_CONFIG_DIR/budgets.json ]] || fail "the budgets file wasn't moved aside"
expect "the file is kept aside" "$(jq -c . "$ALLOT_CONFIG_DIR/budgets.json.imported")" '{"projects":{"/p/a":{"weekly":20}}}'
expect "an old file's paths move to their keys" "$(jq -c . <(allot budget export))" '{"projects":{"a":{"weekly":20}}}'
allot budget default >/dev/null
expect "and reading leaves it alone after" "$(jq -c . <(allot budget export))" '{"projects":{"a":{"weekly":20}}}'
allot reserve set --weekly 15 >/dev/null
expect "an old file keeps its budgets" "$(jq -c .projects <(allot budget export))" '{"a":{"weekly":20}}'

# A file that can't be read is refused, and left where it is with the stored
# budgets untouched.
echo '{' >"$ALLOT_CONFIG_DIR/budgets.json"
if allot budget export >/dev/null 2>"$sandbox/err"; then fail "read an unreadable budgets file"; fi
grep -q "isn't valid JSON" "$sandbox/err" || fail "no reason for the unreadable file: $(cat "$sandbox/err")"
rm "$ALLOT_CONFIG_DIR/budgets.json"
expect "stored budgets survive a bad file" "$(jq -c .projects <(allot budget export))" '{"a":{"weekly":20}}'

# The usage text lists the commands.
[[ $(allot help) == *"reserve allow DIR"* && $(allot help) == *"budget default"* ]] || fail "help doesn't list them"
