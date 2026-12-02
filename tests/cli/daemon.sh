#!/usr/bin/env bash
# The daemon runs under the heap checks its systemd unit sets, and is stopped
# by SIGTERM, not by a crash or an abort.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"
root=$(cd "$(dirname "$0")/../.." && pwd)
unit="$root/pkgbuild/allot.service"

# AddressSanitizer is its own heap checker and must be the first library in the
# process, so it can't be combined with the unit's libc_malloc_debug preload.
# test:sanitize runs the daemon soak instead.
if [[ -n ${ALLOT_SANITIZE:-} ]]; then
  echo "skip: the unit's heap check doesn't combine with AddressSanitizer"
  exit 0
fi

# The unit's own values, so the test can't drift from what ships.
env_args=()
while IFS= read -r line; do env_args+=("${line#Environment=}"); done < <(grep '^Environment=' "$unit")
[[ ${#env_args[@]} -gt 0 ]] || fail "$unit sets no Environment"

# Give the first tick something to scan.
transcript "$sandbox/proj" s1 m1 5 500 >/dev/null

env "${env_args[@]}" "$ALLOT_BIN" daemon >"$sandbox/out" 2>"$sandbox/err" &
pid=$!
# A failed check exits early: stop and reap the daemon, then remove the sandbox.
trap 'kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true; rm -rf "$sandbox"' EXIT
sleep 4
kill -0 "$pid" 2>/dev/null || { wait "$pid" && status=0 || status=$?; fail "the daemon exited early with $status: $(cat "$sandbox/err")"; }
# The tunable only works with libc_malloc_debug loaded: prove the check is active, not just set.
grep -q 'libc_malloc_debug\.so' "/proc/$pid/maps" || fail "libc_malloc_debug is not loaded in the daemon"
kill -TERM "$pid"
wait "$pid" && status=0 || status=$?
pid=
# Killed by SIGTERM (143) or a clean exit: anything else is a crash (139) or an abort (134).
[[ $status -eq 143 || $status -eq 0 ]] || fail "the daemon ended with $status: $(cat "$sandbox/err")"
if grep -qiE 'malloc|free\(\)|corrupt|double free' "$sandbox/err"; then fail "the heap check complained: $(cat "$sandbox/err")"; fi
