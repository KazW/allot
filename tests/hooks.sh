#!/usr/bin/env bash
# Tests the git hooks (.githooks/) and the checks behind them: each runs in a
# throwaway repository, through real `git commit` and `git push`, and must
# refuse what it should and allow what it should.
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
# Hooks inherit GIT_DIR and friends; the repos below must not.
while read -r v; do unset "$v"; done < <(git rev-parse --local-env-vars)
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
# The hooks run mise in the throwaway repo; it has to trust that config.
export MISE_TRUSTED_CONFIG_PATHS="$work"
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_SYSTEM=/dev/null
export GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@example.com GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@example.com

failed=0
pass() { echo "ok   $1"; }
fail() { echo "FAIL $1"; failed=1; }
# holds NAME CMD...: CMD must succeed; refutes NAME CMD...: it must fail.
holds() { local what="$1"; shift; if "$@"; then pass "$what"; else fail "$what"; fi; }
refutes() { local what="$1"; shift; if "$@"; then fail "$what"; else pass "$what"; fi; }

repo="$work/repo"
git init -q -b main "$repo"
cd "$repo"
git config commit.gpgsign false
printf '[tools]\n' >mise.toml
mkdir -p .mise docs src/ui omarchy-plugin
cp -r "$root/.mise/tasks" "$root/.mise/lib" .mise/
cp -r "$root/.githooks" .
cp "$root/docs/code-standards.md" docs/
cp "$root/.clang-tidy" "$root/.clang-format" "$root/.coderabbit.yaml" .
cp "$root/src/.clang-tidy" src/
cp "$root/src/ui/DonutChart.qml" src/ui/
cp "$root/omarchy-plugin/Model.js" "$root/omarchy-plugin/Panel.qml" omarchy-plugin/
# The pre-push hook runs lint and test; stand-ins that look for a marker, so
# the test needn't build anything.
printf '#!/usr/bin/env bash\n[[ ! -e "%s/fail-lint" ]]\n' "$repo" >.mise/tasks/lint/_default
printf '#!/usr/bin/env bash\n[[ ! -e "%s/fail-test" ]]\n' "$repo" >.mise/tasks/test/_default
chmod +x .mise/tasks/lint/_default .mise/tasks/test/_default
# The real memory gate would build and run allot; the pre-push cases below add a
# stand-in for it and check the hook runs it only when the task exists.
rm -f .mise/tasks/test/memory
git add -A
git -c core.hooksPath=/dev/null commit -q -m "chore: baseline"
base="$(git rev-parse HEAD)"
git remote add origin "$work/remote.git"
git init -q --bare -b main "$work/remote.git"

mise run hooks:install >/dev/null
[[ "$(git rev-parse --git-common-dir)" == .git ]] || fail "unexpected layout"
holds "hooks:install sets core.hooksPath" test "$(git config core.hooksPath)" = .githooks

# try_commit MESSAGE: commit what is staged; output goes to $out.
out="$work/out"
try_commit() { git commit -q -m "$1" >"$out" 2>&1; }

# refused NAME MESSAGE [TEXT]: the commit must fail, saying TEXT.
refused() {
  if try_commit "$2"; then
    fail "$1: the commit went through"
    git reset -q --soft HEAD~1
  elif [[ -n ${3:-} ]] && ! grep -q "$3" "$out"; then
    fail "$1: refused, but the output lacks '$3'"
    sed 's/^/     /' "$out"
  else
    pass "$1"
  fi
}
# allowed NAME MESSAGE: the commit must succeed.
allowed() {
  if try_commit "$2"; then pass "$1"; else fail "$1: refused"; sed 's/^/     /' "$out"; git reset -q --soft HEAD 2>/dev/null || true; fi
}
# reset_to_base: forget what the last test staged or committed.
reset_to_base() { git reset -q --hard "$base"; }

approval=$'\n\nStandards-Approved: maintainer, 2026-01-02: raise the limit'

# ---- commit-msg: Conventional Commits
echo "// x" >>src/ui/DonutChart.qml
git add -A
refused "a non-conventional message is refused" "update the chart" "not a Conventional Commit"
refused "a missing type is refused" "Fix: the chart" "not a Conventional Commit"
allowed "a conventional message is allowed" "test: touch a comment"
reset_to_base

# ---- commit-msg: rule changes need the trailer
deviation=$'\n**D9. A new deviation.**\nRule: X. Scope: core. Reason: Y. Risk control: Z.\n'
printf '%s' "$deviation" >>docs/code-standards.md
# Deviations are in section 6; put the new one there rather than at the end.
git checkout -q docs/code-standards.md
awk -v d="$deviation" '/^## 7\./ { printf "%s\n", d } { print }' docs/code-standards.md >docs/new.md
mv docs/new.md docs/code-standards.md
git add -A
refused "a deviation added without the trailer is refused" "docs: add deviation D9" "explicit approval"
allowed "a deviation added with the trailer is allowed" "docs: add deviation D9$approval"
reset_to_base

sed -i '0,/^| R7 return values/s/^| R7 return values/| R7 return values (looser)/' docs/code-standards.md
git add -A
refused "a rule table row changed without the trailer is refused" "docs: loosen R7" "explicit approval"
reset_to_base

sed -i "1a A plain sentence of prose." docs/code-standards.md
git add -A
allowed "prose in the standards needs no trailer" "docs: say a thing"
reset_to_base

sed -i 's/Threshold: 60/Threshold: 90/' src/.clang-tidy
git add -A
refused "a .clang-tidy limit raised without the trailer is refused" "fix: relax the function size" "explicit approval"
allowed "the same with the trailer is allowed" "fix: relax the function size$approval"
reset_to_base

# Amending: the replacement commit is the one checked, against its parent.
amend_out="$work/amend"
# shellcheck disable=SC2329 # called through holds and refutes
amend() { git commit -q "${amend_flag:---amend}" -m "$1" >"$amend_out" 2>&1; }
sed -i 's/Threshold: 60/Threshold: 90/' src/.clang-tidy
git add -A
git commit -q -m "fix: relax the function size$approval"
refutes "an amend that drops the approval trailer is refused" amend "fix: relax the function size"
holds "the refusal says why" grep -q "explicit approval" "$amend_out"
amend_flag=--am refutes "an abbreviated --am is an amend too" amend "fix: relax the function size"
holds "an amend that keeps the trailer is allowed" amend "fix: relax the size$approval"
reset_to_base

echo '# looser' >>.clang-tidy
git add -A
refused "the root .clang-tidy is gated too" "fix: relax tidy" "explicit approval"
reset_to_base

echo "# looser" >>.mise/tasks/lint/tidy
git add -A
refused "a lint gate changed without the trailer is refused" "ci: change tidy" "explicit approval"
reset_to_base

echo "# looser" >>.mise/tasks/test/sanitize
git add -A
refused "a test gate changed without the trailer is refused" "ci: change the sanitize gate" "explicit approval"
reset_to_base

echo "# looser" >>.mise/tasks/test-hooks
git add -A
refused "a standalone test gate (test-*) is gated" "ci: change a test task" "explicit approval"
reset_to_base

echo "Rule changes need nothing." >>docs/code-standards.md
sed -i 's/^## 9\. Changing the rules/&\n\nOr maybe not./' docs/code-standards.md
git add -A
refused "weakening section 9 is gated" "docs: relax section 9" "explicit approval"
reset_to_base

printf 'DisableFormat: true\n' >src/.clang-format
git add -A
refused "a nested .clang-format is gated" "ci: stop formatting src" "explicit approval"
reset_to_base

echo "# rule" >".mise/lib/règles.bash"
git add -A
refused "a gated file with a non-ASCII name is still gated" "ci: add a helper" "explicit approval"
reset_to_base

sed -i 's/Threshold: 60/Threshold: 90/' src/.clang-tidy
git add -A
refused "a fixup! commit still needs the approval trailer" "fixup! fix: relax the function size" "explicit approval"
allowed "a fixup! commit with the trailer is allowed" "fixup! fix: relax the function size$approval"
reset_to_base

echo "# rule" >>.coderabbit.yaml
git add -A
refused ".coderabbit.yaml is gated" "ci: change reviews" "explicit approval"
reset_to_base

echo "# hook" >>.githooks/pre-push
git add -A
refused "the hooks themselves are gated" "ci: change a hook" "explicit approval"
reset_to_base

sed -i 's/Threshold: 60/Threshold: 90/' src/.clang-tidy
git add -A
refused "a trailer with no content is refused" "fix: relax"$'\n\nStandards-Approved:' "explicit approval"
reset_to_base

sed -i 's/Threshold: 60/Threshold: 90/' src/.clang-tidy
git add -A
refused "a one-word approval is refused" "fix: relax$(printf '\n\nStandards-Approved: ok')" "explicit approval"
reset_to_base

# ---- commit-msg: the two surfaces
git config color.diff always
printf -- '-- counter;\n' >>src/ui/DonutChart.qml
git add -A
refused "an unindented decrement statement counts as a chart change, colored diff or not" "feat: tweak" "one surface only"
git config --unset color.diff
reset_to_base

echo "var shade = 1" >>src/ui/DonutChart.qml
git add -A
refused "a chart change on the window alone is refused" "feat: recolor the chart" "one surface only"
allowed "the same with a Surfaces trailer is allowed" "feat: recolor the chart"$'\n\nSurfaces: the bar has no such shade'
reset_to_base

echo "var shade = 1" >>omarchy-plugin/Panel.qml
git add -A
refused "a chart change on the bar alone is refused" "feat: recolor the bar" "one surface only"
reset_to_base

echo "var shade = 1" >>omarchy-plugin/Model.js
git add -A
allowed "Model.js is shared, so it counts for both" "feat: recolor both"
reset_to_base

echo "var shade = 1" >>src/ui/DonutChart.qml
echo "var shade = 1" >>omarchy-plugin/Panel.qml
git add -A
allowed "a change on both surfaces is allowed" "feat: recolor both"
reset_to_base

echo "// just a note" >>src/ui/DonutChart.qml
git add -A
allowed "a comment-only change is not a chart change" "docs: comment the chart"
reset_to_base

# ---- CI: --range catches commits made without the hooks
git checkout -q -b nohooks
echo "x" >>src/ui/DonutChart.qml
echo "[x]" >>.githooks/commit-msg
git add -A
git -c core.hooksPath=/dev/null commit -q -m "wip stuff"
range="$base..HEAD"
if "$repo/.mise/tasks/lint/standards" --range "$range" >"$out" 2>&1; then
  fail "--range: a bad commit passed"
else
  holds "--range refuses a non-conventional commit" grep -q "not a Conventional Commit" "$out"
fi
git commit -q --amend -m "ci: tweak" --no-verify
if "$repo/.mise/tasks/lint/standards" --range "$range" >"$out" 2>&1; then
  fail "--range: an unapproved rule change passed"
else
  holds "--range refuses a rule change without the trailer" grep -q "explicit approval" "$out"
fi
if "$repo/.mise/tasks/lint/surfaces" --range "$range" >"$out" 2>&1; then
  fail "--range: a one-sided chart change passed"
else
  holds "--range refuses a one-sided chart change" grep -q "one surface only" "$out"
fi
git commit -q --amend --no-verify -m "ci: tweak" -m "Standards-Approved: the user approved this in the review" -m "Surfaces: the bar is not affected here"
if "$repo/.mise/tasks/lint/standards" --range "$range" >/dev/null 2>&1 && "$repo/.mise/tasks/lint/surfaces" --range "$range" >/dev/null 2>&1; then
  pass "--range allows the commit once the trailers are there"
else
  fail "--range: refused a commit with its trailers"
fi
git checkout -q main
git branch -q -D nohooks
reset_to_base

# ---- CI: an autosquash commit must be squashed before it is pushed
git checkout -q -b autosquash "$base"
echo "x" >>README.md; git add -A; git commit -q --no-verify -m "fixup! docs: tweak the readme"
refutes "--range refuses an unsquashed autosquash commit" "$repo/.mise/tasks/lint/standards" --range "$base..HEAD"
git reset -q --soft "$base"; git commit -q --no-verify -m "docs: tweak the readme"
holds "--range takes the same change once it is squashed" "$repo/.mise/tasks/lint/standards" --range "$base..HEAD"
git checkout -q main
git branch -q -D autosquash
reset_to_base

# ---- merges: what a resolution changes is checked, git's message is not
tidy_line() { sed -i "s/Threshold: 60/Threshold: $1/" src/.clang-tidy; }
trailer=$'\n\nStandards-Approved: the user approved this in the review'
git checkout -q -b side
tidy_line 70; git add -A; git commit -q --no-verify -m "fix: side$trailer"
git checkout -q main
tidy_line 80; git add -A; git commit -q --no-verify -m "fix: main$trailer"
tip="$(git rev-parse HEAD)"
git merge -q side >/dev/null 2>&1 || true
tidy_line 90
sed -i '/^<<<<<<<\|^=======\|^>>>>>>>/d' src/.clang-tidy
git add -A
git commit -q --no-verify -m "Merge branch 'side'"
refutes "--range refuses a merge whose resolution changed a rule without the trailer" "$repo/.mise/tasks/lint/standards" --range "$base..HEAD"
git reset -q --hard "$tip"
git merge -q --no-edit side >/dev/null 2>&1 || true
git merge --abort 2>/dev/null || true
git checkout -q -b clean "$base"
sed -i "1a prose" docs/code-standards.md; git add -A; git commit -q --no-verify -m "docs: prose"
git checkout -q main
git reset -q --hard "$base"
git merge -q --no-ff -m "Merge branch 'clean'" clean >/dev/null
holds "--range allows a merge that changed no rule, whatever its message" "$repo/.mise/tasks/lint/standards" --range "$base..HEAD"
refutes "--range fails on a range git cannot resolve" "$repo/.mise/tasks/lint/standards" --range "nosuchref..HEAD"
git reset -q --hard "$base"
git branch -q -D side clean

# ---- pre-commit: formatting
mkdir -p src
printf 'int   main( ){return 0;}\n' >src/bad.cpp
git add -A
if ! command -v clang-format >/dev/null; then
  echo "skip pre-commit formatting (clang-format missing)"
else
  refused "unformatted staged C++ is refused" "fix: add a file" "bad.cpp"
  printf 'int main() { return 0; }\n' >src/bad.cpp
  clang-format -i src/bad.cpp
  git add -A
  allowed "formatted staged C++ is allowed" "fix: add a file"
fi
reset_to_base
git clean -fdq src

# ---- pre-push
# Each push goes to a branch of its own, so git always has something to push
# and so always runs the hook.
pushes=0
# shellcheck disable=SC2329 # called through holds and refutes
push() { pushes=$((pushes + 1)); git push -q origin "main:push$pushes" >"$out" 2>&1; }

holds "pre-push allows a push when lint and test pass" push

touch fail-lint
refutes "pre-push refuses when lint fails" push
rm fail-lint
touch fail-test
refutes "pre-push refuses when test fails" push
rm fail-test

printf '#!/usr/bin/env bash\ntouch "%s/memory-ran"\n[[ ! -e "%s/fail-memory" ]]\n' "$repo" "$repo" >.mise/tasks/test/memory
chmod +x .mise/tasks/test/memory
holds "pre-push runs test:memory when the task exists" push
holds "test:memory actually ran" test -e memory-ran
touch fail-memory
refutes "pre-push refuses when test:memory fails" push
rm -f fail-memory memory-ran .mise/tasks/test/memory
holds "pre-push skips test:memory when the task is absent" push

# Deleting a branch pushes nothing, so there is nothing to check.
touch fail-lint
holds "pre-push lets a branch deletion through" git push -q origin ":push1"
# A hook with a skip variable would be a way round the gate.
refutes "no variable skips pre-push" env ALLOT_SKIP_HOOKS=1 SKIP=1 ALLOT_SKIP_MEMORY_GATE=1 bash -c "git push -q origin main:skipped"
rm fail-lint

exit "$failed"
