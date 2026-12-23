# Contributing to allot

Thanks for helping. allot is a small Qt app for [Omarchy](https://omarchy.org/),
so most of what's below is about keeping it that way.

## Issues

Bugs and ideas go in [GitHub issues](https://github.com/KazW/allot/issues).
Describe what you saw and what you expected, and leave out anything private:
your project names, paths, account emails, or usage numbers you don't want
public. Made-up names (`storefront`, `api`) work fine in examples.

## Changes go through pull requests

`master` is protected:

- Nothing is pushed to `master` directly. Work on a branch and open a pull
  request.
- The `ci` check (`mise run ci`: lint, every test, and the sanitizer run) has to pass.
- A pull request needs one approving review. Pushing new commits to it
  dismisses earlier approvals, so it's reviewed as it will land.
- CodeRabbit reviews against `docs/code-standards.md`, configured in
  `.coderabbit.yaml`. A pull request that turns on a standard rule also
  updates that file so reviews enforce it.
- `master` can't be force-pushed or deleted.
- Pull requests land as merge commits. Squash and rebase merging are turned
  off, so every merged branch stays one merge on `master` (which keeps
  `git bisect --first-parent` useful) with its own commits intact beneath it.
  Those commits are what gets merged, so tidy them before review: rebase your
  branch (`git rebase -i --autosquash master`) to fold fixups into the commits they fix
  (CI refuses an unsquashed `fixup!`, `squash!` or `amend!` commit),
  and force-push your branch (`git push --force-with-lease`). Rewriting your
  own branch is fine; only `master` is protected.
- Workflows for pull requests from forks wait for a maintainer to approve
  them before they run.

## Commit messages make the releases

Commits follow [Conventional Commits](https://www.conventionalcommits.org/),
and they aren't just style: every merge to `master` is versioned from them.

| Commit | Release |
| --- | --- |
| `fix: ...` | patch (0.1.0 → 0.1.1) |
| `feat: ...` | minor (0.1.0 → 0.2.0) |
| `feat!: ...` or a `BREAKING CHANGE:` footer | major (minor while the version is 0.x) |
| `docs:`, `test:`, `ci:`, `chore:`, `refactor:`, ... | no release |

Until 1.0, a breaking change bumps the minor (0.3.0 → 0.4.0), not the major.
1.0.0, and any later explicit version, is cut on purpose: merge a commit (an
empty `chore: release 1.0.0` works) with a `Release-As: 1.0.0` footer. It must
be a version greater than the current one, and the release fails if two
different ones are pending. After 1.0, breaking changes bump the major.

A release is tagged `vX.Y.Z`, gets a GitHub release with the changelog, and
is published to the AUR. Write the subject as you'd want it in that
changelog: short, imperative, and about what changes for someone using allot.

## Git hooks

Run `mise run hooks:install` once per clone; it sets `core.hooksPath` to the
tracked `.githooks/` for every worktree. The path is relative, so a worktree
checked out at a revision without `.githooks/` runs no hooks; CI still checks
its commits. Each hook only calls mise tasks, and
CI runs the same tasks. It checks every commit's message and trailers
(`lint:standards`, `lint:surfaces`), so a commit made without the hooks still
fails there; formatting, lint and tests run on the pull request's final tree.

| Hook | Enforces |
| --- | --- |
| `commit-msg` | the subject is a Conventional Commit (`lint:standards`); a commit that touches a rule or a gate (a deviation or rule table in `docs/code-standards.md`, a `.clang-tidy`, `.clang-format`, `.qmllint.ini`, a lint or test gate (`.mise/tasks/lint*`, `test/`, `test-*`), `.coderabbit.yaml`, `.githooks/`) carries a `Standards-Approved: maintainer, <date>: <the change approved>` trailer (the change in the committer's words, never a quote), because rule changes need the user's explicit approval; a chart change on `src/ui/DonutChart.qml` or `omarchy-plugin/Panel.qml` alone (`omarchy-plugin/Model.js` counts for both) carries a `Surfaces: <reason>` trailer (`lint:surfaces`) |
| `pre-commit` | the staged C++ is formatted (`lint:format -- --staged`) |
| `pre-push` | `mise run lint` and `mise run test`, and `mise run test:memory` when that task exists; there is no way to skip it |

CI runs `lint:standards` and `lint:surfaces` over a pull request's commits
(`--range BASE..HEAD`). `mise run test-hooks` proves each hook refuses what it
should in a throwaway repository.

## Finding your way around

The C++17 core uses ports and adapters. Dependencies point inward: adapters
call services in `src/app/`, services use the rules and interfaces in
`src/domain/`, and neither layer depends on Qt. Includes are relative to
`src/`, for example `#include "domain/usage.h"`.

- Start at `src/main.cpp` for the desktop binary. `src/cli/` handles commands
  and the daemon, `src/mcp/` serves MCP requests, and `src/ui/` contains the
  Qt Quick window and its `Backend`. These adapters parse input and present
  results. Put decisions shared across them in a service.
- `src/runtime.cpp` wires services to concrete adapters in `src/infra/`,
  including SQLite storage, budget files, notifications and provider
  integrations. `edges.pri` lists sources shared by the app and Qt tests.
- For a new metered provider, implement [Provider](src/domain/provider.h)
  under `src/infra/`, register it in `Runtime` and add its sources to
  `edges.pri`. `MeteredPlan` exposes the declaration, accounts and readings
  needed for reports on a [hub](docs/hub.md). A local `Provider` also
  supplies usage, integration and project resolution. The ChatGPT scanner
  records tokens only, not a metered plan.
- Services work with the windows declared by `ProviderInfo`. Window IDs key
  budgets, readings and JSON reports. Prefix new IDs with the provider ID
  (like `agy.gemini.weekly`); Claude's original IDs stay unprefixed for
  compatibility. See [Antigravity](docs/antigravity.md) for a second plan.
- The [bar widget](omarchy-plugin/) runs in Omarchy's shell. Its `Model.js`
  shares segment geometry and hit testing with `src/ui/DonutChart.qml`.
- The two Qt-free programs have separate entry points in `src/push/` and
  `src/headless/`. [allot-push](docs/allot-push.md) relays scanned usage to
  a hub; [headless allot](docs/headless.md) reads fleet reports from it.
  They use `src/infra/curl/` for HTTP.

## Building and testing

Tools are pinned with [mise](https://mise.jdx.dev/) (`mise.toml`); Qt 6 and a
C++ compiler come from the system (`base-devel qt6-base qt6-declarative
qt6-wayland`), and so do clang-tidy and clang-format (`clang`) and clazy
(`clazy`), which `mise run lint` needs (they have to match the system LLVM and
Qt); cppcheck is pinned by mise. The hub contract test also needs Python 3
with the pinned development dependencies in `tests/cli/requirements.txt`.
Install them once and activate that environment before testing:

```sh
python3 -m venv build/contract-env
source build/contract-env/bin/activate
pip install -r tests/cli/requirements.txt
```

That test also checks the hub's JSON against `workfort.allot.v1`, the schema
other services read it with, copied from Work-Fort/Proto to `tests/cli/proto/`.
A new hub route fails it until `tests/cli/hub_proto.py` maps the route to its
messages, or lists it as untyped. A field added to `/v1/pools` or `/v1/select`
goes into Proto first, then the copy here moves to that release.

Tasks are scripts in `.mise/tasks/`:

```bash
mise run build     # build/app/allot, build/push/allot-push and build/headless/allot
mise run test      # Qt unit tests, the CLI tests, and the rest of the suites (including the hooks)
mise run test:sanitize   # tests + daemon soak under ASan/UBSan (part of ci)
mise run lint      # every linter below; fix with clang-format -i
mise run ci        # what the ci check runs
mise run install   # build the Arch package and install it with pacman
```

Each release also publishes `ghcr.io/kazw/allot-build`, an Arch image with all
of these tools installed ([container/build.Dockerfile](container/build.Dockerfile)),
tagged `vX.Y.Z` and `latest`. In it a fresh clone runs `mise run ci` without
installing anything, as the unprivileged user `build`. A tool or package added to CI goes in that file too.

The build uses qmake6 and make. `mise run build-portable` builds the two
Qt-free programs for static distribution. The desktop package recipes are
in `pkgbuild/` (local install) and `aur/` (release).

`mise run lint` is strict, and CI runs it:

| Task | Checks |
| --- | --- |
| `lint:cpp` | builds the core library, the app and the tests with `-Wall -Wextra -Wpedantic -Wshadow -Wconversion ...` and `-Werror` (`ALLOT_WERROR=1`; package builds never use it) |
| `lint:tidy` | clang-tidy, per `.clang-tidy`, every finding an error |
| `lint:clazy` | clazy's Qt checks (levels 0 to 2 and a set of manual ones, see `docs/code-standards.md`), every finding an error |
| `lint:cppcheck` | cppcheck (warning, style, performance, portability) over `src/`, every finding an error |
| `lint:format` | clang-format, per `.clang-format` (`clang-format -i` on the files it names fixes it) |
| `lint:qml` | qmllint over `src/ui/*.qml` and `omarchy-plugin/*.qml` |
| `lint:actions` | actionlint over `.github/workflows/` |
| `lint:shell`, `lint:packaging` | shellcheck, and the two packages agreeing |
| `lint:layers` | `src/domain` includes no infrastructure (files, processes, SQL, network, QML) and `src/app` includes nothing from `src/infra` |
| `lint:core` | the core rules that need no judgment, from the token stream and the AST: no `throw`/`try`/`catch`, RTTI, `new`/`delete`, I/O or clock headers and calls, preprocessor beyond `#include`, `#pragma once` and `ALLOT_EXPECT`; a `while`/`do` has a `// loop bound:` comment; a function returning a status is `[[nodiscard]]` (`mise run test-lint-core` proves each fires; the list is in `docs/code-standards.md` 5.6) |
| `lint:assertions` | the core (`src/domain`, `src/app`) averages at least 2 `ALLOT_EXPECT` per non-trivial function, counted from the AST (`docs/code-standards.md` 5.4; `mise run test-assertions` proves the counting); an assertion is for a program-state invariant, never for data from outside |
| `lint:std-core` | `src/domain` and `src/app` build with the C++17 standard library alone: each file and header is compiled with no Qt on the include path; a compiler that fails for any reason fails the check (`mise run test-lint-std-core` proves it) |
| `lint:cpp` (core) | the core is its own static library (`core/core.pro`) compiled with `-fno-exceptions -fno-rtti` and no Qt include path; the app (`app/app.pro`) and the tests link it, and `allot.pro` builds the three in order |

A check that misfires on a Qt idiom gets a `NOLINT(check): D<n>, reason` on
that line (`// cppcheck-suppress id // D<n>` for cppcheck), where `D<n>` is an existing deviation in section 6 of
`docs/code-standards.md`. A new deviation merges in its own pull request
before anything refers to it. Turning one off for good is a change to `.clang-tidy` or `.qmllint.ini`
and needs a reason written next to it.

Every change comes with tests: Qt Test cases in `tests/allot_tests.cpp` for the
logic, shell tests in `tests/cli/` for the commands, and
`tests/bar/ModelTest.qml` for the bar widget's slice and donut logic. Tests run offscreen
and never touch your real `~/.claude` or allot data.

For a new port, add a fake in `tests/fakes.h` and test the service against
it. `FakeProvider` declares `fake.week` and `fake.day` so tests catch
assumptions about any particular plan's windows.

## Trying changes without real data

`mise run run` opens your real data. For manual checks, use the sandbox
instead. The CLI tests and sandbox tasks share `tests/sandbox.bash`, which
isolates `HOME`, XDG directories and data paths and stubs desktop commands.

```sh
mise run sandbox -- status                       # fresh temporary directory
mise run sandbox -- --name trial --seed DIR status  # copy synthetic fixtures
mise run sandbox -- --name trial status          # reuse build/sandbox/trial
mise run sandbox:window -- --shot window.png     # offscreen; Qt warnings fail
mise run sandbox:demo -- --shot demo.png         # calibrated, connected sample
mise run sandbox:bar -- --shot bar.png --focus 1 --used 65
```

To compare revisions, `mise run build-ref -- REF` prints the path to a
baseline binary. Pass `--bin PATH` before the command in `sandbox` or before
`--shot` in `sandbox:window` to try that build with the same fixtures.
Set `ALLOT_SCREENSHOT_WEEK=N` to step back N weeks before a window capture.
The bar preview paints the donut on synthetic data; `Panel.qml` itself
requires the Omarchy shell.

## Conventions

- The window follows the Omarchy theme and language live, like Omarchy's own
  apps. Visible strings go through `qsTr()` (QML) or `tr()` (C++), with `%1`
  placeholders rather than glued sentences; add the Danish translation in
  `src/i18n/da.json` when you add a string.
- The bar widget in `omarchy-plugin/` runs inside Omarchy's shell: every
  `Text` with data in it uses `textFormat: Text.PlainText`, and its strings
  live in `omarchy-plugin/i18n/`.
- Screenshots in issues, pull requests, or the README use made-up data:
  use the [demo sandbox](#trying-changes-without-real-data).
- Comments explain why, in full sentences.
