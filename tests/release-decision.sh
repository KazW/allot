#!/usr/bin/env bash
# Tests .github/scripts/release-decision.sh: how a push to master is versioned.
set -euo pipefail

script="$(cd "$(dirname "$0")/.." && pwd)/.github/scripts/release-decision.sh"
failed=0

# check <description> <expected stdout, newline-separated, or FAIL> <previous> <release type> <commit messages>
check() {
  local name="$1" expected="$2" out status=0
  out="$("$script" "$3" "$4" <<<"$5" 2>/dev/null)" || status=$?
  if [[ $expected == FAIL ]]; then
    ((status != 0)) || { echo "FAIL $name: expected a failure, got '$out'"; failed=1; return; }
  elif ((status != 0)) || [[ $out != "$expected" ]]; then
    echo "FAIL $name: expected '$expected', got '$out' (exit $status)"
    failed=1
    return
  fi
  echo "ok   $name"
}

check "0.x feat: minor through the normal path" "action=normal" 0.3.0 minor "feat: x"
check "0.x fix: patch through the normal path" "action=normal" 0.3.0 patch "fix: x"
check "0.x breaking: minor, not major" "action=minor" 0.3.0 major "feat!: x"
check "0.x breaking footer: minor, not major" "action=minor" 0.3.0 major $'feat: x\n\nBREAKING CHANGE: y'
check "1.x breaking: major" "action=normal" 1.2.0 major "feat!: x"
check "Release-As 1.0.0: tag v1.0.0" $'action=custom\ncustom_tag=1.0.0' 0.9.2 "" $'chore: release 1.0.0\n\nRelease-As: 1.0.0'
check "Release-As wins over a breaking change" $'action=custom\ncustom_tag=1.0.0' 0.9.2 major $'feat!: x\n\nfix: y\n\nRelease-As: 1.0.0'
check "Release-As repeated, same value" $'action=custom\ncustom_tag=2.0.0' 1.4.0 major $'chore: a\n\nRelease-As: 2.0.0\n\nchore: b\n\nRelease-As: 2.0.0'
check "Release-As equal to the current version fails" FAIL 1.0.0 "" $'chore: x\n\nRelease-As: 1.0.0'
check "Release-As lower than the current version fails" FAIL 1.2.0 minor $'chore: x\n\nRelease-As: 1.1.9'
check "Release-As that is not X.Y.Z fails" FAIL 0.9.0 "" $'chore: x\n\nRelease-As: one'
check "conflicting Release-As fails" FAIL 0.9.0 "" $'chore: a\n\nRelease-As: 1.0.0\n\nchore: b\n\nRelease-As: 1.1.0'
check "no release" "action=none" 0.3.0 "" "docs: x"
check "a Release-As in prose is not a footer" "action=none" 0.3.0 "" "docs: explain Release-As: 1.0.0"

# The workflow pipes the script into tee, so it must fail on the script's exit.
workflow="$(dirname "$script")/../workflows/release.yml"
if sed -n '/name: Decide how to tag/,/name: Bump version/p' "$workflow" | grep -c 'set -o pipefail' >/dev/null; then
  echo "ok   the decide step fails when the script does"
else
  echo "FAIL the decide step lacks pipefail: a rejected Release-As would pass"
  failed=1
fi

exit "$failed"
