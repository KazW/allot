#!/usr/bin/env bash
# Project names and merges: rename, merge, unmerge, list, and every view
# that follows them (status, status line, hook, MCP).
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

api="$sandbox/work/api"
shop="$sandbox/work/storefront"
old="$sandbox/work/old-storefront"
shop_file="$(transcript "$shop" s1 msg_1 30 4000)"
old_file="$(transcript "$old" s2 msg_2 40 1000)"
transcript "$api" s3 msg_3 50 2000 >/dev/null
statusline_input "$shop" "$shop_file" 40 10 | allot statusline >/dev/null

# --- rename ---
allot project rename "$api/" payments --json >"$sandbox/out"
expect "rename ok" "$(jq -r .ok "$sandbox/out")" true
expect "rename display name" "$(jq -r .displayName "$sandbox/out")" payments
expect "rename path canonical" "$(jq -r .project "$sandbox/out")" api
expect "file written" "$(jq -r --arg p "${api##*/}" '.names[$p]' <(allot budget export))" payments

status="$(allot status --all --json)"
expect "status shows the name" "$(jq -r --arg p "${api##*/}" '.projects[] | select(.path == $p) | .name' <<<"$status")" payments
(cd "$api" && allot status) | grep -c "^payments " >/dev/null || fail "status text doesn't show the name"
allot budget set "$api" --weekly 50 >/dev/null
expect "budget untouched by rename" "$(allot budget list --json | jq -r --arg p "${api##*/}" '.projects[$p].weekly')" 50
expect "budget list holds the stored shares and what applies" "$(allot budget list --json | jq -c 'keys')" '["projects","shares"]'

line="$(jq -nc --arg p "$api" '{cwd:$p, workspace:{current_dir:$p}}' | allot statusline)"
[[ $line == *payments* ]] || fail "status line doesn't show the name: $line"

allot project list --json >"$sandbox/out"
expect "list names" "$(jq -r --arg p "${api##*/}" '.names[$p]' "$sandbox/out")" payments
allot project list | grep -c "named payments" >/dev/null || fail "text list lacks the name"

allot project rename "$api" --clear >/dev/null
expect "cleared name" "$(allot project list --json | jq -c .names)" "{}"
expect "folder name is back" "$(allot status --all --json | jq -r --arg p "${api##*/}" '.projects[] | select(.path == $p) | .name')" api

if allot project rename "$api" 2>"$sandbox/err" >/dev/null; then fail "accepted rename without a name"; fi
if allot project rename "$api" x --clear 2>/dev/null >/dev/null; then fail "accepted a name with --clear"; fi
if allot project rename "$api" "  " 2>/dev/null >/dev/null; then fail "accepted a blank name"; fi

# --- merge ---
allot budget set "$old" --weekly 3 >/dev/null
before="$(allot status --all --json)"
old_share="$(jq -r --arg p "${old##*/}" '.projects[] | select(.path == $p) | .weekly.percent' <<<"$before")"
shop_share="$(jq -r --arg p "${shop##*/}" '.projects[] | select(.path == $p) | .weekly.percent' <<<"$before")"

allot project merge "$old" "$shop" --json >"$sandbox/out"
expect "merge ok" "$(jq -r .ok "$sandbox/out")" true
expect "target had no budget" "$(jq -r .bothHadBudgets "$sandbox/out")" false
status="$(allot status --all --json)"
expect "one project fewer" "$(jq '.projects | length' <<<"$status")" "$(jq '.projects | length - 1' <<<"$before")"
expect "usage folded" "$(jq -r --arg p "${shop##*/}" '[.projects[] | select(.path == $p) | .weekly.percent][0] | . * 100 | round' <<<"$status")" \
  "$(awk -v a="$old_share" -v b="$shop_share" 'BEGIN { printf "%d", (a + b) * 100 + 0.5 }')"
expect "merged list" "$(jq -r --arg p "${shop##*/}" '.projects[] | select(.path == $p) | .merged[0]' <<<"$status")" "${old##*/}"
expect "budget followed the merge" "$(jq -r --arg p "${shop##*/}" '.projects[] | select(.path == $p) | .weekly.budget' <<<"$status")" 3
expect "status in the old folder is the target" "$(cd "$old" && allot status --json | jq -r .project.path)" "${shop##*/}"
allot project list | grep -c "merged into ${shop##*/}" >/dev/null || fail "text list lacks the merge"
if allot budget set "$old" --weekly 9 2>"$sandbox/err" >/dev/null; then fail "set a budget on a merged project"; fi
grep -q "merged into" "$sandbox/err" || fail "no reason for refusing a budget on a merged project"

# The hook, the status line, and MCP see the merged project.
hook_input() { jq -nc --arg p "$1" --arg t "$2" '{session_id:"s9", transcript_path:$t, cwd:$p, hook_event_name:"UserPromptSubmit", prompt:"hi"}'; }
expect "hook blocks the target" "$(hook_input "$shop" "$shop_file" | allot hook | jq -r .decision)" block
expect "hook blocks the old folder" "$(hook_input "$old" "$old_file" | allot hook | jq -r .decision)" block
mcp="$(cd "$old" && printf '%s\n' \
  '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"test","version":"1"}}}' \
  '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"budget_status","arguments":{}}}' | allot mcp | jq -c 'select(.id == 2)')"
expect "mcp resolves the merged folder" "$(jq -r .result.structuredContent.project.path <<<"$mcp")" "${shop##*/}"
expect "mcp budget" "$(jq -r .result.structuredContent.project.weekly.budget <<<"$mcp")" 3

# A target budget wins, and the CLI says so.
allot budget set "$shop" --weekly 60 >/dev/null
allot project unmerge "$old" >/dev/null
allot project merge "$old" "$shop" --json >"$sandbox/out"
expect "both had budgets" "$(jq -r .bothHadBudgets "$sandbox/out")" true
allot project unmerge "$old" >/dev/null
allot project merge "$old" "$shop" | grep -c "budget applies" >/dev/null || fail "text output doesn't say whose budget wins"
expect "target's budget wins" "$(allot status --all --json | jq -r --arg p "${shop##*/}" '.projects[] | select(.path == $p) | .weekly.budget')" 60

# Name survives a merge into it; chains; refusals.
allot project rename "$shop" shop >/dev/null
expect "target keeps its name" "$(allot status --all --json | jq -r --arg p "${shop##*/}" '.projects[] | select(.path == $p) | .name')" shop
allot project merge "$shop" "$api" >/dev/null
expect "chain resolves" "$(cd "$old" && allot status --json | jq -r .project.path)" api
if allot project merge "$api" "$old" 2>"$sandbox/err" >/dev/null; then fail "accepted a cycle"; fi
grep -q loop "$sandbox/err" || fail "no reason for refusing a cycle"
if allot project merge "$api" "$api/" 2>"$sandbox/err" >/dev/null; then fail "accepted a self-merge"; fi
grep -q itself "$sandbox/err" || fail "no reason for refusing a self-merge"
expect "--json error" "$(allot project merge "$api" "$old" --json 2>/dev/null | jq -r .ok || true)" false
if allot project rename "$old" nope 2>"$sandbox/err" >/dev/null; then fail "renamed a merged project"; fi

# --- unmerge restores the split ---
allot project unmerge "$shop" >/dev/null
allot project unmerge "$old" --json >"$sandbox/out"
expect "unmerge ok" "$(jq -r .ok "$sandbox/out")" true
expect "merges empty" "$(allot project list --json | jq -c .merges)" "{}"
after="$(allot status --all --json)"
expect "split restored" "$(jq -c '[.projects[] | {path, p: .weekly.percent}] | sort_by(.path)' <<<"$after")" \
  "$(jq -c '[.projects[] | {path, p: .weekly.percent}] | sort_by(.path)' <<<"$before")"
expect "old budget back" "$(allot budget list --json | jq -r --arg p "${old##*/}" '.projects[$p].weekly')" 3
if allot project unmerge "$old" 2>/dev/null >/dev/null; then fail "unmerged a project that isn't merged"; fi
if allot project frobnicate 2>/dev/null >/dev/null; then fail "accepted an unknown action"; fi

# --- which budget governs: the first to join, and the message says so ---
z="$sandbox/work/zeta"; a="$sandbox/work/alpha"; target="$sandbox/work/target"
allot budget set "$z" --weekly 40 >/dev/null
allot budget set "$a" --weekly 25 >/dev/null
allot project merge "$z" "$target" --json >"$sandbox/out"
expect "first merge, no conflict" "$(jq -r .bothHadBudgets "$sandbox/out")" false
allot project merge "$a" "$target" --json >"$sandbox/out"
expect "second merge conflicts" "$(jq -r .bothHadBudgets "$sandbox/out")" true
expect "the earlier budget governs" "$(jq -r .budgetFrom "$sandbox/out")" "${z##*/}"
expect "note names it" "$(jq -r .note "$sandbox/out")" "Both projects had budgets: ${z##*/}'s budget applies, and ${a##*/}'s is kept and returns if you unmerge."
expect "report agrees" "$(allot status --all --json | jq -r --arg p "${target##*/}" '.projects[] | select(.path == $p) | .weekly.budget')" 40

# --- a checkout is keyed by its origin remote's name, whatever git's environment says ---
repo="$sandbox/work/checkout"
other="$sandbox/work/other"
mkdir -p "$repo" "$other"
# Under a git hook (pre-push runs these tests) GIT_DIR names the repository
# being pushed: set up the fixtures with none of git's environment.
fixture_git() (
  while read -r name; do unset "$name"; done < <(compgen -e | grep '^GIT_')
  git "$@"
)
fixture_git -C "$repo" init -q && fixture_git -C "$repo" remote add origin https://example.invalid/team/widgets.git
fixture_git -C "$other" init -q && fixture_git -C "$other" remote add origin https://example.invalid/team/gadgets.git
transcript "$repo" s9 msg_9 10 500 >/dev/null
# A git hook exports GIT_DIR for its own repository; the folder's remote still decides.
expect "keyed by the origin remote" "$(cd "$repo" && GIT_DIR="$other/.git" allot status --json | jq -r .project.path)" widgets

# --- a folder that projects are kept in, with usage of its own, doesn't take them in ---
kept="$sandbox/kept"
fixture_git init -q "$kept/site"
fixture_git -C "$kept/site" remote add origin https://example.test/website.git
fixture_git init -q --bare "$kept/tool/.repo"
transcript "$kept" k1 msg_k1 30 10 >/dev/null
transcript "$kept/site/src" k2 msg_k2 30 10 >/dev/null
transcript "$kept/tool" k3 msg_k3 30 10 >/dev/null
transcript "$kept/diary" k4 msg_k4 30 10 >/dev/null
# A plain folder with no repository in it is a project, with all that is inside it.
transcript "$kept/diary/drafts" k5 msg_k5 30 5 >/dev/null
status="$(allot status --all --json)"
expect "a plain project holds its subfolders" "$(jq -r '.projects[] | select(.path == "diary") | .allTime.output' <<<"$status")" 15
expect "and they aren't projects" "$(jq -c '[.projects[] | select(.path == "drafts")]' <<<"$status")" "[]"
for project in kept website tool; do
  expect "$project is its own project" "$(jq -r --arg p "$project" '.projects[] | select(.path == $p) | .allTime.output' <<<"$status")" 10
done
