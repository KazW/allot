#!/usr/bin/env bash
# The sandbox guard: a missing or real-home path refuses to run, and the
# sandbox task runs the binary.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"
root=$(cd "$(dirname "$0")/../.." && pwd)
real="$(sandbox_real_home)"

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
out=$(env -u ALLOT_STATE_DIR bash "$root/.mise/tasks/sandbox/_default" --version 2>"$sandbox/err") || fail "sandbox --version failed: $(cat "$sandbox/err")"
[[ -n $out ]] || fail "sandbox --version printed nothing"
grep -q '^sandbox: ' "$sandbox/err" || fail "sandbox didn't say where it lives"
