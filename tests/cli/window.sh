#!/usr/bin/env bash
# The window opens offscreen on a sandbox with a report to show, and neither
# crashes nor warns. A budget makes the window apply a report with a project
# and a window of each kind the provider declares; the weekly-only budget
# leaves the others following it, which the window shows as such.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

project="$sandbox/work/app"
file="$(transcript "$project" s1 msg_1 30 4000)"
statusline_input "$project" "$file" 20 10 | allot statusline >/dev/null
allot budget set "$project" --weekly 30 >/dev/null

# The default budget, the reserve (reached here) and a reserve user show too,
# and so does each panel, without a warning.
echo '{"projects":{"'"$project"'":{"weekly":30},"'"$sandbox"'/work/planned":{"weekly":8}},"default":{"weekly":5},"reserve":{"weekly":10},"reserveUsers":["'"$sandbox"'/work/infra"]}' >"$ALLOT_CONFIG_DIR/budgets.json"

for open in "" limits add budget; do
  status=0
  QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 QT_MESSAGE_PATTERN='QTMSG[%{type}] %{message}' \
    ALLOT_SCREENSHOT_OPEN="$open" ALLOT_SCREENSHOT="$sandbox/shot-${open:-main}.png" timeout -k 2 30 "$ALLOT_BIN" open 2>"$sandbox/stderr" || status=$?
  ((status == 0)) || fail "the window ${open:+with $open }exited $status: $(head -c 400 "$sandbox/stderr")"
  [[ -s $sandbox/shot-${open:-main}.png ]] || fail "the window ${open:+with $open }saved no screenshot"
  problems="$(sandbox_qt_problems <"$sandbox/stderr")"
  [[ -z $problems ]] || fail "the window ${open:+with $open }warned: $problems"
done
