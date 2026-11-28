#!/usr/bin/env bash
# The sandbox guard: a missing or real-home path refuses to run, symlinks
# can't lead out of it, and the sandbox task runs the binary.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"
root=$(cd "$(dirname "$0")/../.." && pwd)
real="$(sandbox_real_home)"
task="$root/.mise/tasks/sandbox/_default"
reused="$root/build/sandbox/guard-$$"
trap 'rm -rf "$sandbox" "$reused" "$reused-seed"' EXIT

(sandbox_verify) || fail "a correct sandbox was refused"

# Each variable, unset or moved to the real home or outside the sandbox, must stop the run.
for name in "${SANDBOX_PATH_VARS[@]}"; do
  if (unset "$name"; sandbox_verify) 2>"$sandbox/err"; then fail "$name unset was accepted"; fi
  grep -q "$name is unset" "$sandbox/err" || fail "no reason for unset $name: $(cat "$sandbox/err")"
  if (export "$name=$real/.local/state/allot"; sandbox_verify) 2>"$sandbox/err"; then fail "$name in the real home was accepted"; fi
  grep -q "$name=.*outside the sandbox" "$sandbox/err" || fail "no reason for $name outside: $(cat "$sandbox/err")"
done
if (export XDG_STATE_HOME="$real"; sandbox_verify) 2>"$sandbox/err"; then fail "the real home itself was accepted"; fi
grep -q "real home" "$sandbox/err" || fail "no reason for the real home: $(cat "$sandbox/err")"
if (export CLAUDE_CONFIG_DIR="$sandbox/x"; sandbox_verify) 2>/dev/null; then fail "CLAUDE_CONFIG_DIR was left set"; fi
if (sandbox_setup "$real") 2>/dev/null; then fail "set up in the real home"; fi
if (PATH="${PATH#"$SANDBOX_ROOT/stubs:"}"; sandbox_verify) 2>/dev/null; then fail "a missing notify-send stub was accepted"; fi

# The task runs the binary inside a sandbox of its own (the script, since mise
# itself can't run with this test's HOME).
out=$(bash "$task" --version 2>"$sandbox/err") || fail "sandbox --version failed: $(cat "$sandbox/err")"
[[ -n $out ]] || fail "sandbox --version printed nothing"
grep -q '^sandbox: ' "$sandbox/err" || fail "sandbox didn't say where it lives"

# Qt problems are found by message type, whatever the wording.
problems=$(sandbox_qt_problems <<'LINES'
sandbox: /tmp/x
QTMSG[debug] qml: hello warning
QTMSG[info] started
QTMSG[warning] file:///Main.qml:3:5: Invalid property assignment: double expected
QTMSG[critical] something broke
QTMSG[fatal] gone
Gtk-WARNING **: cannot open display
LINES
)
expect "classified lines" "$(wc -l <<<"$problems")" 4
grep -q 'double expected' <<<"$problems" || fail "a typed warning without keywords was missed"
[[ -z $(sandbox_qt_problems <<<$'QTMSG[debug] fine\nQTMSG[info] fine') ]] || fail "debug and info flagged"

# A symlink already in a reused sandbox must not be followed out of it.
name="guard-$$"
bash "$task" --name "$name" --version >/dev/null 2>&1 || fail "named sandbox didn't start"
mkdir "$sandbox/outside"
mv "$reused/home/.config" "$sandbox/moved-config"
ln -s "$sandbox/outside" "$reused/home/.config"
if bash "$task" --name "$name" --version >/dev/null 2>"$sandbox/err"; then fail "a symlinked XDG_CONFIG_HOME was followed"; fi
grep -q 'outside the sandbox' "$sandbox/err" || fail "no reason for the symlink: $(cat "$sandbox/err")"
[[ -z $(ls -A "$sandbox/outside") ]] || fail "something was written through the symlink"

# Seeds: regular fixtures copy in; symlinks that lead out are refused.
seed="$sandbox/seed"
mkdir -p "$seed/projects/p"
echo '{}' >"$seed/projects/p/a.jsonl"
echo '{"projects":{}}' >"$seed/budgets.json"
name="guard-$$-seed"
reused="$root/build/sandbox/$name"
trap 'rm -rf "$sandbox" "$root/build/sandbox/guard-$$" "$reused"' EXIT
bash "$task" --name "$name" --seed "$seed" --version >/dev/null 2>&1 || fail "a plain seed was refused"
[[ -f $reused/home/.claude/projects/p/a.jsonl && -f $reused/home/.config/allot/budgets.json ]] || fail "seed wasn't copied"
echo secret >"$sandbox/outside/real"
ln -s "$sandbox/outside/real" "$seed/projects/p/leak.jsonl"
if bash "$task" --name "$name" --seed "$seed" --version >/dev/null 2>"$sandbox/err"; then fail "a seed symlink out was accepted"; fi
grep -q 'seed symlink' "$sandbox/err" || fail "no reason for the seed symlink: $(cat "$sandbox/err")"
mv "$seed/projects/p/leak.jsonl" "$sandbox/moved-leak"
ln -s "$sandbox/outside" "$reused/home/.claude/projects/escape"
if bash "$task" --name "$name" --seed "$seed" --version >/dev/null 2>"$sandbox/err"; then fail "a destination symlink out was accepted"; fi
grep -q 'outside the sandbox' "$sandbox/err" || fail "no reason for the destination symlink: $(cat "$sandbox/err")"

# Files the sandbox appends or copies to must not be links or directories.
name="guard-$$-files"
reused="$root/build/sandbox/$name"
trap 'rm -rf "$sandbox" "$root/build/sandbox/guard-$$" "$root/build/sandbox/guard-$$-seed" "$root/build/sandbox/guard-$$-outside" "$reused"' EXIT
bash "$task" --name "$name" --version >/dev/null 2>&1 || fail "named sandbox didn't start"
: >"$reused/real-log"
ln -s "$reused/real-log" "$reused/stub.log"
if bash "$task" --name "$name" --version >/dev/null 2>"$sandbox/err"; then fail "a stub.log symlink was accepted"; fi
grep -q 'stub.log is a symlink' "$sandbox/err" || fail "no reason for the stub.log link: $(cat "$sandbox/err")"
[[ ! -s $reused/real-log ]] || fail "stub.log was written through the link"
mv "$reused/stub.log" "$sandbox/moved-log"
mkdir -p "$reused/home/.config/allot/budgets.json"
if bash "$task" --name "$name" --seed "$seed" --version >/dev/null 2>"$sandbox/err"; then fail "a directory budgets.json was accepted"; fi
grep -q 'budgets.json is a directory' "$sandbox/err" || fail "no reason for the directory: $(cat "$sandbox/err")"
[[ -z $(ls -A "$reused/home/.config/allot/budgets.json") ]] || fail "the seed was copied into the directory"

# A hard link to a file elsewhere (a scratch file on the same filesystem) is
# refused, and the file is left alone.
outside="$root/build/sandbox/guard-$$-outside"
mkdir -p "$outside"
echo original >"$outside/file"
rmdir "$reused/home/.config/allot/budgets.json"
ln "$outside/file" "$reused/home/.config/allot/budgets.json"
if bash "$task" --name "$name" --seed "$seed" --version >/dev/null 2>"$sandbox/err"; then fail "a hard-linked budgets.json was accepted"; fi
grep -q 'more than one hard link' "$sandbox/err" || fail "no reason for the hard link: $(cat "$sandbox/err")"
expect "hard-linked file" "$(cat "$outside/file")" original
unlink "$reused/home/.config/allot/budgets.json"
bash "$task" --name "$name" --seed "$seed" --version >/dev/null 2>&1 || fail "a single-link budgets.json was refused"
expect "hard-linked file after" "$(cat "$outside/file")" original

# A binary that never takes the screenshot is cut off, not waited for.
printf '#!/bin/sh\nsleep 30\n' >"$sandbox/hang"
chmod +x "$sandbox/hang"
if ALLOT_WINDOW_TIMEOUT=2 bash "$root/.mise/tasks/sandbox/window" --bin "$sandbox/hang" 2>"$sandbox/err"; then fail "a hanging binary passed"; fi
grep -q "didn't finish the capture" "$sandbox/err" || fail "no timeout reason: $(cat "$sandbox/err")"
