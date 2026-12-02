# Code standard for allot: a strict core, relaxed edges

Status: proposal, nothing here is enforced yet. Written 2026-12-01 against
`master` at c777134 and the toolchain on the dev machine (clang 23.1.3).

The goal is a high-reliability, high-performance standard for the hexagon's
inside (`src/domain`, `src/app`) in the spirit of NASA/JPL's Power of Ten,
with the rules that fight the outside world (Qt, SQLite, D-Bus, files,
processes) confined to the adapters (`src/infra`, `src/cli`, `src/mcp`,
`src/ui`, `src/runtime.*`, `main.cpp`).

## 1. The candidates

| Standard | Maintainer, status | Cost and licence | Language | Fit for a Qt app | Free machine checking |
| --- | --- | --- | --- | --- | --- |
| [Power of Ten](https://web.eecs.umich.edu/~imarkov/10rules.pdf) (Holzmann, IEEE Computer, 2006) | JPL Laboratory for Reliable Software; frozen paper, 10 rules | Free to read | C | Ideas carry over; wording is C (`malloc`, `setjmp`, ellipsis macros) | Partly: compiler warnings, clang-tidy, clang analyzer. No C++ edition exists. |
| [JPL Institutional Coding Standard for C](https://yurichev.com/mirrors/C/JPL_Coding_Standard_C.pdf) (D-60411) | JPL; v1.0, March 2009; the public copy omits LOC-5/6 (MISRA text) | Free (external-distribution version) | C only; four levels LOC-1..4, then MISRA-C:2004 | Same as above; I found no JPL C++ edition | Rules cite their MISRA and Power of Ten parents, so the mapping is easy |
| [JSF AV C++](https://www.stroustrup.com/JSF-AV-rules.pdf) (Lockheed Martin, doc 2RDU00001 Rev C) | Lockheed Martin; December 2005, not updated since; Stroustrup calls it a good rule set for safety- and performance-critical code ([ISO C++ FAQ](https://isocpp.org/wiki/faq/coding-standards)) | Free, distribution A (public) | C++03 (pre-C++11) | Bans exceptions (AV 208), heap after init (AV 206), recursion (AV 119); the library bans (stdio, time.h, abort, getenv) don't fit Qt, which is why it applies to the core only | No tool targets it by name; many rules map to clang-tidy and warnings |
| [MISRA C++:2023](https://misra.org.uk/product/misra-cpp2023/) | MISRA; published October 2023, TC1 in 2026; the current edition | Paid; single-user licence for a named person, on-screen use only. Free: nothing of the rule text | C++17 (ISO 14882:2017) | Written for embedded; exceptions and dynamic memory are allowed with rules, not banned. Qt's types and moc need deviations | None free. [Cppcheck's manual](https://cppcheck.sourceforge.io/manual.html) says the open-source MISRA addon covers MISRA only partially and needs rule texts you licence; a third-party comparison lists MISRA C++:2023 under Cppcheck Premium only. Commercial: Axivion, Polyspace, Helix QAC, Parasoft, Klocwork, SonarQube Enterprise |
| AUTOSAR C++14 guidelines | AUTOSAR; for C++14. [MathWorks](https://www.mathworks.com/help/bugfinder/misra-cpp-2023-rules-and-directives.html) and [Perforce](https://www.perforce.com/blog/qac/misra-cpp-2023-intro) describe MISRA C++:2023 as the update of MISRA C++:2008 that incorporates the AUTOSAR rules; I found no primary MISRA statement on the merger | I believe the PDF is free, not re-checked | C++14 | Automotive; adds design, toolchain and documentation rules beyond code | Same tool vendors; clang-tidy covers a slice |
| High Integrity C++ 4.0 | Programming Research, now Perforce; v4.0, October 2013, 155 rules ([history](https://sdtimes.com/major-update-to-high-integrity-c-coding-standard-hic/)); dormant | Free to read | C++11 | Reasonable, but see status | `hicpp-*` in clang-tidy is deprecated in LLVM 22 and removed for 23 ("due to license issues"; [LLVM note](https://lists.llvm.org/pipermail/llvm-branch-commits/2026-April/091750.html)). `hicpp-signed-bitwise` and `hicpp-exception-baseclass` moved to `bugprone-signed-bitwise` and `bugprone-std-exception-baseclass`. Our `.clang-tidy` never enabled `hicpp-*`, so nothing breaks |
| [SEI CERT C++](https://cmu-sei.github.io/secure-coding-standards/sei-cert-cpp-coding-standard/) | CMU SEI; the 2016 edition is the last full one, the site is being rebuilt on GitHub (work in progress); rules only, no recommendations published | Free | C++14 era | Security and undefined behaviour; exceptions are assumed to exist (ERR rules) | Best of the lot: clang-tidy `cert-*` (aliases of `bugprone-*`, `misc-*`, `modernize-*`), already on |
| [C++ Core Guidelines](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines) | Stroustrup and Sutter; living document, MIT-style licence | Free | C++17 and C++20 mainly | Good; `cppcoreguidelines-owning-memory` can't see Qt's parent-child ownership (why it is off) | clang-tidy `cppcoreguidelines-*`, already on. Profiles (type, bounds, lifetime) are the model for a strict subset |
| Qt-specific: [clazy](https://github.com/KDE/clazy) | KDE; Clang plugin, 50+ Qt checks, levels 0 to 2 | Free | any | Built for Qt | Detaching containers, `qstring-allocations`, `old-style-connect`. Useful for the performance half |

Nothing I found bases a C++ standard explicitly on Power of Ten. SciTools
CodeCheck and Klocwork ship Power of Ten checkers (commercial), and the
[ISO C++ FAQ](https://isocpp.org/wiki/faq/coding-standards) advises against
C standards "slightly modified for C++". JSF AV is the closest thing to "JPL
for C++": its AV 119, 206 and 208 are Power of Ten rules 1, 3 and the
exception ban, and JPL's C standard cites MISRA the same way JSF does.

## 2. Recommendation

Adopt a short house standard, "allot core profile", instead of a whole
published one:

- Skeleton: the ten Power of Ten rules, restated for C++17 (section 3).
  Short enough to remember and to review against.
- Source of the extra rules: JSF AV C++ (free, public, C++, written for
  performance-critical code as well as safe code) and the free CERT C++ and
  Core Guidelines rules that clang-tidy already enforces. Where JSF is
  C++03-era (single exit AV 113, arrays AV 97, library bans AV 22 to 25), take
  the Power of Ten or Core Guidelines position instead.
- Use MISRA C++:2023 only as an optional reference, if the user buys a copy.
  It can't be enforced without a paid tool, and its text can't be copied into
  the repo. Don't build the profile on it.
- Don't build on HIC++: dormant, and clang-tidy dropped its module.
- Enforce it with what is free: compiler warnings, clang-tidy with a stricter
  per-directory config, a grep-style lint like `lint:layers`, sanitizers, and
  optionally cppcheck and clazy.
- Apply the strict profile to `src/domain` and `src/app` only. The edges follow
  the baseline in section 4.
- Deviations are written down (section 3, "Deviations"), with a reason, in
  this file. A `NOLINT(check): reason` on one line is the per-site form, as
  CONTRIBUTING.md already says. JSF's approval ladder (AV 4 to 6: should, will,
  shall rules, with a deviation comment) is the model: here the reviewer is the
  approval.

## 3. The core profile (`src/domain`, `src/app`)

Numbers are what the checks will use; they are starting points.

| # | Rule | Power of Ten / JSF origin | C++17 form |
| --- | --- | --- | --- |
| C1 | No `goto`, `setjmp`, `longjmp`, and no recursion, direct or indirect | P10 R1; JSF AV 119, AV 20 | As stated. A graph or tree walk uses a worklist with a bound |
| C2 | Every loop has a bound a reader can see: a range-for over a container, or a counted `for`. `while`/`do` need a `// loop bound: ...` comment naming the bound | P10 R2 | The tool can't prove bounds; the convention makes them reviewable. Existing example: `Budgets::resolve` already bounds its merge-chain walk and says why |
| C3 | No owning raw pointers: no `new`, `delete`, `malloc`, and no smart pointers in the core (ports are references, built and owned by `runtime.*`). Reserve capacity up front (`reserve`) and don't allocate inside per-sample loops | P10 R3; JSF AV 206 | See deviation D1: Qt value types allocate, so "none after init" can't hold literally |
| C4 | A function is at most 60 lines, 5 parameters, nesting depth 4, cognitive complexity 25 | P10 R4; JSF AV 1 (200 SLOC) and AV 3 (cyclomatic 20), tightened to the P10 figure | Existing exception to remove: `ReportService::build` (144 lines) |
| C5 | Assertions on preconditions and invariants, side-effect free, with an explicit recovery action (section 5.4) | P10 R5 | One `ALLOT_EXPECT` macro, the only macro in the core. Density target: see open question 3 |
| C6 | Smallest scope: declare at first use, `const` by default, no non-const globals, no mutable statics | P10 R6 | Already checked by `misc-const-correctness` and `cppcoreguidelines-avoid-non-const-global-variables` (both in the existing families) |
| C7 | Every returned status is used: every fallible function is `[[nodiscard]]`; callers test it; a deliberate ignore is `static_cast<void>(...)` with a comment. Parameters are validated at the top of a function that can be misused | P10 R7; JSF AV 115 | 90 `[[nodiscard]]` already in the core. `Outcome` and `QString *error` out-parameters exist; prefer `Outcome` |
| C8 | No preprocessor beyond `#include`, header guards (`#pragma once`) and `ALLOT_EXPECT`; no conditional compilation in the core | P10 R8 | `cppcoreguidelines-macro-usage` |
| C9 | No raw pointer arithmetic, no `reinterpret_cast`, no `const_cast`, no C-style casts, no `void *`, no varargs, no unions. A non-owning `const T *` returned from a lookup ("may be null") is allowed; nothing deeper than one level | P10 R9; JSF AV 97 (arrays) | `cppcoreguidelines-pro-type-*`, `-Wold-style-cast` |
| C10 | Warnings on from day one and at their strictest, zero tolerated; static analysis on every build | P10 R10 | Already so: `-Werror` plus tidy as errors |
| C11 | No exceptions: no `throw`, `try`, `catch`. Errors are values (`Outcome`, optionals, empty results). Functions in the core that can't fail are `noexcept` where it costs nothing | JSF AV 208 | The code has none today (0 `throw`/`catch`/`try` in `src`). Qt only throws `std::bad_alloc` ([Qt doc](https://doc.qt.io/qt-6/exceptionsafety.html)); we don't handle it |
| C12 | No RTTI use: no `dynamic_cast`, `typeid`; no `static_cast` downcast. Polymorphism is through the ports (virtual interfaces), single level, no multiple inheritance of implementation | JSF AV 178 to 182 | `misc-multiple-inheritance`, `cppcoreguidelines-pro-type-static-cast-downcast` |
| C13 | No custom templates, no `std::function` in a hot path, no lambdas that capture by reference and outlive the call. Standard algorithms and Qt containers are fine | JSF AV 101 to 106 (templates need review) | Review. The core has no `template` today; `std::function` appears three times (`BatchSink`, `ScanProgress`, `BudgetService::edit`) |
| C14 | The core includes no I/O, time, process, thread, random or logging facilities: it asks a port (`Clock`, etc.) | JSF AV 22, 24, 25 in spirit | `lint:layers` already blocks the Qt I/O headers; extend it to `<chrono>` clocks, `<random>`, `<thread>`, `<iostream>`, `<cstdio>`, `qDebug` |
| C15 | Switches cover every enumerator or have a default; no fallthrough; no implicit conversions between enum and int | JSF; Core Guidelines | `-Wimplicit-fallthrough` (on), `bugprone-switch-missing-default-case`, `-Wswitch` |

### Deviations from the published rules (stated, not hidden)

- D1, Qt value types in the core. `QString`, `QVector`, `QHash` allocate, so
  P10 R3 and JSF AV 206 can't hold. The core keeps them: swapping them for `std`
  types or fixed arrays is a rewrite for little gain in a program that isn't
  hard real time. The rule becomes C3 above: no ownership by hand, reserve
  once, don't allocate per sample. Revisit if open question 1 goes the other way.
- D2, multiple exit points. JSF AV 113 wants one; Power of Ten says early return
  is fine. Early return is fine here (guard clauses).
- D3, exceptions are not banned at the edges (Qt, SQLite wrappers may throw
  `std::bad_alloc`), only unused. Nothing in the repo throws, so this is a
  statement of fact, not a relaxation.
- D4, the library bans of JSF AV 22 to 25 (stdio, time, abort, getenv) apply to
  the core only.
- D5, 200-line SLOC and cyclomatic 20 (JSF) are replaced by the stricter 60-line
  Power of Ten figure plus cognitive complexity.

## 4. The edges (`src/infra`, `src/cli`, `src/mcp`, `src/ui`, `src/runtime.*`, `main.cpp`)

Relaxed, because the libraries need it:

- Allowed: `new` with a QObject parent (Qt owns it), `QObject`, signals and
  slots, `qobject_cast`, Qt and SQLite and D-Bus types, `QString` I/O, files,
  processes, threads, timers, lambdas in `connect`, `std::unique_ptr` for
  non-QObject resources, `std::function`, templates from libraries.
- Still required: no recursion (use `QDirIterator` or a worklist), no `goto`, no
  throw in our code, `[[nodiscard]]` and checked results (a failed SQLite step, a
  failed `QProcess`, a short write are errors, not ignorable), warnings clean,
  the baseline `.clang-tidy` clean, one level of pointer indirection in our own
  types, no C-style casts, no `reinterpret_cast` unless a library API demands it
  (with `NOLINT` and a reason).
- Loops over external input need a bound that doesn't depend on the input being
  well formed: a maximum line length and file size for transcripts, a maximum
  entries count for a directory listing, a timeout on a process. The scanner
  reads gigabytes by design, so the bound is "per line" and "per batch", not "per
  file".
- Signals and slots: a slot never throws ([Qt doc](https://doc.qt.io/qt-6/exceptionsafety.html):
  undefined behaviour); use the pointer-to-member `connect` form (clazy's
  `old-style-connect`).
- The one place `catch` is acceptable is around `app.exec()` if we ever want to
  report `bad_alloc` and exit, as Qt documents. Not planned.

## 5. Enforcement

### 5.1 Compiler flags

`warnings.pri` already has `-Wall -Wextra -Wpedantic -Wshadow -Wconversion
-Wsign-conversion -Wold-style-cast -Wnon-virtual-dtor -Woverloaded-virtual
-Wcast-align -Wnull-dereference -Wdouble-promotion -Wformat=2
-Wimplicit-fallthrough`. Candidates to add (GCC and Clang accept these, but
try each on the dev compiler first and drop any that is noisy on Qt):

```
-Wcast-qual -Wuseless-cast -Wduplicated-cond -Wduplicated-branches -Wlogical-op
-Wmissing-declarations -Wredundant-decls -Wundef -Wextra-semi
-Wzero-as-null-pointer-constant -Wsuggest-override -Walloca -Wvla
-Wstack-usage=<bytes> -Wframe-larger-than=<bytes>
```

`-Wstack-usage` is the closest cheap check for Power of Ten's "bounded stack"
argument; set the limit from a first run and ratchet it down. Core-only flags
can't be set per directory in qmake without more plumbing, so the first step is
a global set, and the stricter ones go into the `lint:core` task below.

`-fanalyzer` is out: [GCC's own doc](https://gcc.gnu.org/onlinedocs/gcc/Static-Analyzer-Options.html)
says the analyzer is for C code in that release. The Clang analyzer
(`clang-analyzer-*`) runs inside clang-tidy and is already on.

### 5.2 clang-tidy: a stricter config in the core

clang-tidy takes the `.clang-tidy` in the closest parent directory of the file
and, with `InheritParentConfig: true`, applies it on top of the parent
([docs](https://clang.llvm.org/extra/clang-tidy/index.html)). So add
`src/domain/.clang-tidy` and `src/app/.clang-tidy` (or one shared file via
symlink) that inherit the root and add:

```yaml
InheritParentConfig: true
Checks: >
  misc-no-recursion,
  cppcoreguidelines-avoid-goto,
  cppcoreguidelines-avoid-do-while,
  cppcoreguidelines-no-malloc,
  cppcoreguidelines-owning-memory,
  cppcoreguidelines-pro-bounds-avoid-unchecked-container-access,
  bugprone-exception-escape,
  bugprone-unused-return-value,
  bugprone-unchecked-optional-access,
  bugprone-assert-side-effect,
  bugprone-switch-missing-default-case,
  bugprone-signed-bitwise,
  bugprone-std-exception-baseclass,
  misc-multiple-inheritance,
  readability-function-size,
  readability-function-cognitive-complexity,
  readability-avoid-nested-conditional-operator,
  readability-convert-member-functions-to-static
CheckOptions:
  readability-function-size.LineThreshold: 60
  readability-function-size.StatementThreshold: 50
  readability-function-size.BranchThreshold: 15
  readability-function-size.ParameterThreshold: 5
  readability-function-size.NestingThreshold: 4
  readability-function-cognitive-complexity.Threshold: 25
  bugprone-assert-side-effect.AssertMacros: ALLOT_EXPECT
  bugprone-unused-return-value.CheckedFunctions: <list, see below>
```

Notes:

- Names marked above as moved or new (`bugprone-signed-bitwise`,
  `bugprone-std-exception-baseclass`) are the post-hicpp names; confirm each
  check exists in the clang the project pins before relying on it (the local
  clang is 23.1.3). The same goes for `cppcoreguidelines-avoid-do-while` and
  `bugprone-multiway-paths-covered`. The full list is on the
  [clang-tidy checks page](https://clang.llvm.org/extra/clang-tidy/checks/list.html).
- Several of these are already on through the family globs; the point of the
  child config is the ones the root switches off and that are right in the
  core: `cppcoreguidelines-owning-memory`,
  `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access`,
  `readability-function-cognitive-complexity`,
  `readability-avoid-nested-conditional-operator`. In YAML, a child can't
  un-disable a parent's `-check` except by listing the check again after it;
  verify the merged result with `clang-tidy --list-checks` on a core file
  once, by hand or in a task.
- `cppcoreguidelines-owning-memory` works in the core because no Qt
  parent-child `new` happens there.
- `bugprone-unused-return-value` only knows the functions in its option plus
  `[[nodiscard]]`-style standard ones. Rely on `[[nodiscard]]` (compiler
  enforced, already pervasive) and add `-Wunused-result`-style discipline: new
  fallible functions in ports must carry it. `modernize-use-nodiscard`
  (already on) flags const members that return values.
- `lint:tidy` today checks that every `-name` in the root `Checks:` has a reason
  comment. Extend it to every `.clang-tidy` under `src/`.
- Cert checks (`cert-*`) and `bugprone-*` stay on everywhere. They are the
  machine-checkable part of SEI CERT C++, since the `cert-*` checks are
  aliases of those families.

### 5.3 A `lint:core` task for what clang-tidy can't say

A mise task in `.mise/tasks/lint/core`, in the style of `lint:layers`, that
greps `src/domain` and `src/app` and fails on:

- `\bnew\b|\bdelete\b|malloc|calloc|make_unique|make_shared|unique_ptr|shared_ptr`
- `\bthrow\b|\bcatch\b|\btry\b`
- `dynamic_cast|typeid|reinterpret_cast|const_cast|qobject_cast`
- `\bgoto\b|setjmp|longjmp`
- `#define` other than `ALLOT_EXPECT`, and `#if`/`#ifdef`
- `<chrono>|<random>|<thread>|<iostream>|<cstdio>|qDebug|qWarning|std::rand`
- `\bwhile\b|\bdo\b` on a line with no `loop bound:` comment
- `template\s*<` (review trigger, not a hard ban: allow with a `NOLINT`-style
  marker comment naming the reason)

A grep is crude (comments and strings can trip it, like the "claude" check in
`lint:layers`), but it is consistent with how the project already enforces the
layer rule, and false positives are fixed by rewording.

### 5.4 Assertion convention

One macro in `src/domain/contract.h`, the only macro in the core:

```cpp
// True when the condition holds. When it doesn't, a test or debug build aborts
// with the file and line; a release build returns false and the caller takes
// its recovery action (an Outcome::failure, an empty result).
#define ALLOT_EXPECT(cond) ((cond) ? true : allot::contractViolated(#cond, __FILE__, __LINE__))
```

```cpp
Outcome BudgetService::set(const QString &id, int percent) {
    if (!ALLOT_EXPECT(percent >= 0 && percent <= 100))
        return Outcome::failure(tr("Percent out of range"));
    ...
}
```

This matches Power of Ten R5 ("explicit recovery action", side-effect free,
boolean) and keeps a long-running daemon from aborting on its user's data in
release. `contractViolated` lives in `domain/contract.cpp`; whether it aborts
is a compile definition set by the unit-test and sanitizer builds
(`ALLOT_STRICT`), not an `#ifdef` in the core. `bugprone-assert-side-effect`
checks that the expression has no side effects.

### 5.5 Dynamic checking and other analysers

- Sanitizers: the `ci-sanitizers` worktree already has a commit (46198e3) that runs
  the tests and a daemon soak under ASan and UBSan. Land that, then consider
  TSan for the daemon's threads. They cover the part of CERT and Power of Ten
  (bounds, lifetime, overflow) that no static check proves.
- Library hardening for the test and sanitizer builds: `-D_GLIBCXX_ASSERTIONS`
  (libstdc++ checks `operator[]`, `front`, `back`). Not verified here; try it.
- cppcheck, optional: `cppcheck --std=c++17 --enable=warning,performance,portability
  --inline-suppr --error-exitcode=1 --library=qt src/domain src/app`. It finds
  some things clang-tidy doesn't (and `unusedFunction` needs whole-program mode).
  The free MISRA addon is C only in practice; don't add it for C++.
- clazy, optional, edges especially: `clazy-standalone -checks=level1 -p
  build/compdb`. Its `detaching-temporary` and `range-loop-detach` serve the
  "high performance" half (Qt's implicit sharing makes accidental copies
  expensive); `old-style-connect` serves the signals and slots rule.
  Needs `clazy` installed next to clang, like clang-tidy now.

### 5.6 Per-file mapping, in short

| Power of Ten | Compiler | clang-tidy | lint:core | Other |
| --- | --- | --- | --- | --- |
| R1 control flow | | `misc-no-recursion`, `cppcoreguidelines-avoid-goto` | goto, setjmp | |
| R2 loop bounds | | `bugprone-infinite-loop` | `while`/`do` needs `loop bound:` | review |
| R3 no heap after init | `-Walloca -Wvla` | `cppcoreguidelines-no-malloc`, `-owning-memory`, `performance-*` | `new`, smart pointers | ASan, review |
| R4 function size | `-Wframe-larger-than` | `readability-function-size`, cognitive complexity | | |
| R5 assertions | | `bugprone-assert-side-effect` | | density by review or a script that counts `ALLOT_EXPECT` per function |
| R6 scope | `-Wshadow` | `misc-const-correctness`, `cppcoreguidelines-avoid-non-const-global-variables` | | |
| R7 return values | `-Wunused-result` via `[[nodiscard]]` | `bugprone-unused-return-value`, `modernize-use-nodiscard` | | |
| R8 preprocessor | `-Wundef` | `cppcoreguidelines-macro-usage` | `#define`, `#if` | |
| R9 pointers | `-Wold-style-cast -Wcast-align -Wcast-qual` | `cppcoreguidelines-pro-type-*`, `-pro-bounds-*` | casts | |
| R10 warnings | `-Wall -Wextra -Werror`... | `WarningsAsErrors: '*'` | | sanitizers, cppcheck |

## 6. What the current code needs

A read-only skim of `src/domain` and `src/app` (about 2,600 lines, 31 files; no build or run):

| Rule | State today | Work |
| --- | --- | --- |
| C1 recursion, goto | None seen | Turn the check on; probably zero findings |
| C2 loops | 98 loops; 59 range-for, about 39 iterator loops over a Qt container (bounded by the container), 1 `while` in `Budgets::mergedInto` (a breadth-first walk bounded by the merge map but not obviously so) | Small: add a `loop bound:` comment, or a counted bound like `Budgets::resolve` has. The iterator loops are fine under C2 (they end at `end()`), but `modernize-loop-convert` style rewrites are cheap |
| C3 allocation, ownership | No `new`, `delete` or smart pointers in the core (the grep hits are the word "new" in comments). Ports are references. Qt value types allocate (D1). 3 `std::function` | Nothing to change, apart from D1 and the `std::function` question |
| C4 function size | Only two functions over 40 lines: `fillWindow` (45) and `ReportService::build` (144) | One real refactor: split `build` into steps. Cognitive complexity may flag a few more once it is on (it is off today) |
| C5 assertions | Zero in all of `src` (no `assert`, `Q_ASSERT`, nothing) | The largest item: add `ALLOT_EXPECT` to the preconditions of the roughly 100 to 150 non-trivial core functions; mechanical, but each needs thought about the recovery action. Pair with tests that violate each |
| C6 scope, const | Already enforced by `misc-const-correctness` (readability and cppcoreguidelines families) | None |
| C7 return values | 90 `[[nodiscard]]` in the core; `Outcome` carries errors; `Budgets::merge(..., QString *error)` is an out-parameter returning bool | Small: `merge` to `Outcome`; confirm every fallible port method is `[[nodiscard]]` |
| C8 macros | None (`#define` count is 0) | Add `ALLOT_EXPECT` only |
| C9 pointers, casts | 6 non-owning `const T *` lookup returns (`Report::window`, `Report::find`, `Integration::part`, `ProviderInfo::window`...) and one `QString *error` | Fine as is under C9; optionally return `std::optional`/reference-wrapper to be stricter |
| C10 warnings | Already `-Werror` plus tidy as errors | Add the extra flags in 5.1; expect a handful of fixes |
| C11 exceptions | None anywhere in `src` | Add the grep check only |
| C12 RTTI | `qobject_cast`/`dynamic_cast` only in `main.cpp` and `infra/omarchy/translator.cpp` (edges) | None in the core |
| C13 templates | None | None |
| C14 no I/O | `lint:layers` already blocks the Qt I/O headers | Add `<chrono>`, `<random>`, `<thread>`, `<iostream>`, `qDebug` to the pattern list |

Rough size: tooling (child `.clang-tidy`, `lint:core`, flags, `lint:tidy`
extension) is one small PR; the `ReportService::build` split is one
refactor; the assertion pass is the bulk, perhaps 100 to 150 edits plus
tests, in one or two PRs by area. Edges: the edges aren't audited here beyond
confirming there are no `throw`, `catch` or `try` anywhere in `src`; the
sanitizer CI is already in flight on its own branch.

## 7. Open questions

1. Qt value types in the core (D1). Keep `QString`/`QVector`/`QHash` in the
   domain and live with "no allocation per sample", or move the domain to
   `std::string`/`std::vector`/`std::array` so the core could one day build with
   no Qt at all? The first is days of work; the second is a rewrite of every
   port signature and its tests.
2. Exceptions: lint-only ban (cheap, enough today), or also compile with
   `-fno-exceptions`? Qt's own doc says out-of-memory is then undefined
   behaviour, and the Arch Qt package is built with exceptions, so this is a
   risk to weigh, not a free win. Recommendation: lint-only.
3. Assertion density: Power of Ten says two per function on average, written
   for C functions of up to 60 lines. Many core functions are three-line
   accessors. Target "every non-trivial function states its preconditions", or
   a measured average across functions over 5 statements?
4. Release behaviour of `ALLOT_EXPECT`: return false and recover (proposed), or
   abort in all builds like a hardware watchdog? A daemon that holds a user's
   budget data argues for recovery.
5. Is the aim a defensible claim ("follows JPL Power of Ten adapted to C++17,
   with documented deviations") or an auditable one (MISRA C++:2023
   compliance)? The second needs the paid standard and a paid checker, and the
   Qt types and moc code need a formal deviation record. I'd say the first.
6. Edge strictness: should the cli, mcp and infra layers also get cognitive
   complexity and function-size limits (the CLI command handlers and test
   cases are the stated reason they are off today)? Proposal: no, but cap new
   functions at 100 lines.
7. Extra analysers: add cppcheck and clazy, or keep the toolchain to what the
   `clang` package already provides? Each adds an install step to the Arch CI
   image and the contributor setup.
8. Should `ReportService::build` be refactored first as the proof that C4 is
   achievable, before turning the check on?
9. The JSF `will`/`shall` ladder with approval by lead and product manager
   (AV 4 to 6) is overkill for a small project. Is "a written deviation in
   this file, approved in review" enough?
