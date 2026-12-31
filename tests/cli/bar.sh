#!/usr/bin/env bash
# The bar widget: its slice logic under plain Qt, its manifest under
# Omarchy's validator, and `allot bar install` linking it in a sandbox.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"
root=$(cd "$(dirname "$0")/../.." && pwd)

output=$(QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 qml6 "$root/tests/bar/ModelTest.qml" 2>&1)
grep -q '^.*PASS ' <<<"$output" || fail "model test didn't run: $output"
if grep -q 'FAIL \|Error\|error' <<<"$output"; then fail "model: $output"; fi

# Pixels: a segment covering the whole turn still leaves the donut's hole clear.
status=0
output=$(QT_QPA_PLATFORM=offscreen QT_FORCE_STDERR_LOGGING=1 timeout -k 2 30 qml6 "$root/tests/bar/BarRingTest.qml" -- --dir "$sandbox" 2>&1) || status=$?
grep 'bar donut' <<<"$output" >&2 || true
((status == 0)) || fail "bar ring test exited $status: $output"
grep -q 'PASS bar donut' <<<"$output" || fail "bar ring test didn't run: $output"
if grep -q 'FAIL \|Error\|error' <<<"$output"; then fail "bar ring: $output"; fi

# The panel opens on the fleet unless its settings say this machine.
jq -e '.barWidget | .defaults.scope == "Fleet" and ([.schema[] | select(.key == "scope")]
  | length == 1 and (.[0] | .type == "enum" and .options == ["Fleet", "This machine"] and .defaultValue == "Fleet"))' \
  "$root/omarchy-plugin/manifest.json" >/dev/null || fail "the manifest's scope setting doesn't default to the fleet"

if command -v omarchy-plugin-validate >/dev/null; then
  omarchy-plugin-validate "$root/omarchy-plugin" >/dev/null || fail "manifest is invalid"
fi

# Install links the packaged widget and asks Omarchy to enable it; fake
# Omarchy's commands so nothing touches the real shell.
fake="$sandbox/bin"
mkdir -p "$fake"
for cmd in omarchy-shell omarchy-restart-shell omarchy-plugin-enable omarchy-plugin-disable; do
  printf '#!/bin/sh\necho "%s $*" >>"%s/calls"\n' "$cmd" "$sandbox" >"$fake/$cmd"
  chmod +x "$fake/$cmd"
done
export PATH="$fake:$PATH" ALLOT_PLUGIN_SOURCE="$root/omarchy-plugin"
"$ALLOT_BIN" bar install >/dev/null || fail "bar install failed"
[[ $(readlink "$HOME/.config/omarchy/plugins/allot.bar") == "$root/omarchy-plugin" ]] || fail "plugin isn't linked"
grep -q 'omarchy-plugin-enable allot.bar --after omarchy.agents' "$sandbox/calls" || fail "widget wasn't enabled"
"$ALLOT_BIN" bar install >/dev/null || fail "reinstalling failed"
grep -q 'omarchy-restart-shell' "$sandbox/calls" || fail "reinstall didn't reload the shell"
"$ALLOT_BIN" bar remove >/dev/null || fail "bar remove failed"
[[ ! -e $HOME/.config/omarchy/plugins/allot.bar ]] || fail "link left behind"
