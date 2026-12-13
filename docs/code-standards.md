# Code standard for allot

Status: decided 2026-12-02, adopted step by step (section 8). Until a step
lands, the check it names is not enforced. Written against `master` after
PR #34 and the toolchain on the dev machine (clang 23.1.3).

The direction, in the maintainer's words: make the rules with as few
deviations as possible, move the core to `std::`, and go with the stricter
options.

The aim is an auditable standard, in the spirit of NASA/JPL's Power of Ten and
aligned with MISRA C++:2023 as far as free tools can check it. The strict part
is the hexagon's inside (`src/domain`, `src/app`, "the core"). The edges
(`src/infra`, `src/cli`, `src/mcp`, `src/ui`, `src/runtime.*`, `main.cpp`) get
the same size and complexity limits and the same review; their only deviations
are the ones Qt forces.

## 1. Decisions

1. The core uses only the C++17 standard library: no Qt type, no Qt header.
   Conversions happen in the adapters at the ports.
2. No exceptions in the core: banned by lint, and the core is compiled with
   `-fno-exceptions` as its own static library. Edges may catch only at the
   adapter boundary and convert to `Outcome`.
3. Assertion density is measured: at least 2 `ALLOT_EXPECT` per non-trivial
   core function on average, enforced by a CI script.
4. `ALLOT_EXPECT` aborts in every build, release included. systemd restarts
   the daemon; `coredumpctl` keeps the evidence.
5. MISRA C++:2023 alignment, as auditable as free tooling allows. A certified
   compliance claim is not made (section 7).
6. Edges get the core's function limits: 60 lines, 5 parameters, nesting 4,
   cognitive complexity 25.
7. clang-tidy, clazy and cppcheck all run in `mise run lint` and CI, and any
   finding fails.
8. `ReportService::build` is split (PR #34), so the 60-line limit can go on.
9. Every deviation is a numbered entry in section 6. It exists only once the
   maintainer has merged it.

## 2. Sources and how they are used

| Standard | Used for |
| --- | --- |
| [Power of Ten](https://web.eecs.umich.edu/~imarkov/10rules.pdf) (Holzmann, 2006) | The skeleton: ten rules, restated for C++17 in section 3. The "P10" column below |
| [JSF AV C++](https://www.stroustrup.com/JSF-AV-rules.pdf) (Lockheed Martin, 2005; free) | The extra C++ rules: no exceptions (AV 208), no recursion (AV 119), heap after init (AV 206), RTTI (AV 178 to 182), templates (AV 101 to 106). Where it is C++03-era (single exit AV 113, arrays AV 97) the Power of Ten or MISRA position wins |
| [MISRA C++:2023](https://misra.org.uk/product/misra-cpp2023/) | The target for alignment. Paid, single-user licence; rule text can't be copied into the repo. Section 5.6 maps topics, not rule text |
| [SEI CERT C++](https://cmu-sei.github.io/secure-coding-standards/sei-cert-cpp-coding-standard/) | Free. Machine-checked by clang-tidy `cert-*` (aliases of `bugprone-*`, `misc-*`) |
| [C++ Core Guidelines](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines) | Free. `cppcoreguidelines-*` in clang-tidy; the profiles (type, bounds, lifetime) are the model for the subset |
| [clazy](https://github.com/KDE/clazy) | Qt-specific checks (detaching containers, old-style connect), mostly for the edges |

Not used: AUTOSAR C++14 (superseded by MISRA C++:2023, which absorbed its
rules), High Integrity C++ (dormant; clang-tidy dropped `hicpp-*`).

## 3. The core (`src/domain`, `src/app`)

Core code is C++17 and the standard library, nothing else, and it builds
without exceptions. A violation is a defect unless it carries a deviation
reference (section 6).

| # | Rule | Origin | Check |
| --- | --- | --- | --- |
| C1 | No `goto`, `setjmp`, `longjmp`; no recursion, direct or indirect. A tree walk uses a worklist with a bound | P10 R1; JSF AV 119 | `misc-no-recursion`, `cppcoreguidelines-avoid-goto`, `lint:core` |
| C2 | Every loop has a bound a reader can see: a range-for, a counted `for`, or an iterator loop that ends at `end()`. A `while`/`do` carries a `// loop bound: ...` comment naming the bound | P10 R2 | `bugprone-infinite-loop`, `lint:core`, review |
| C3 | No `new`, `delete`, `malloc`; no smart pointers; ports are references owned by `runtime.*`. Containers `reserve` up front and don't allocate inside per-sample loops (deviation D1) | P10 R3; JSF AV 206 | `cppcoreguidelines-no-malloc`, `-owning-memory`, `lint:core`, ASan |
| C4 | A function is at most 60 lines, 5 parameters, nesting depth 4, cognitive complexity 25 | P10 R4; JSF AV 1, 3 | `readability-function-size`, `readability-function-cognitive-complexity` |
| C5 | Assertions on preconditions and invariants, side-effect free, at the measured density of section 5.4 | P10 R5 | `bugprone-assert-side-effect`, `lint:assertions` |
| C6 | Smallest scope: declare at first use, `const` by default, no non-const globals, no mutable statics | P10 R6 | `misc-const-correctness`, `cppcoreguidelines-avoid-non-const-global-variables` |
| C7 | Every returned status is used. Fallible functions are `[[nodiscard]]` and return `Outcome` or an optional, never an `error` out-parameter. A deliberate ignore is `static_cast<void>(...)` with a comment | P10 R7; JSF AV 115 | `-Wunused-result`, `bugprone-unused-return-value`, `modernize-use-nodiscard`, `lint:core` |
| C8 | No preprocessor beyond `#include`, `#pragma once` and `ALLOT_EXPECT` (D2). No conditional compilation | P10 R8 | `cppcoreguidelines-macro-usage`, `lint:core` |
| C9 | No pointer arithmetic, `reinterpret_cast`, `const_cast`, C-style cast, `void *`, varargs, union. A non-owning `const T *` returned from a lookup ("may be null") is allowed; no deeper than one level | P10 R9 | `cppcoreguidelines-pro-type-*`, `-Wold-style-cast -Wcast-qual` |
| C10 | Warnings at their strictest, zero tolerated; static analysis on every build | P10 R10 | `-Werror`, tidy as errors, cppcheck, clazy |
| C11 | No exceptions: no `throw`, `try`, `catch`. Errors are values. The library is built with `-fno-exceptions` | JSF AV 208 | `lint:core`, the compiler |
| C12 | No RTTI: no `dynamic_cast`, `typeid`, downcasting `static_cast`. Polymorphism only through port interfaces, one level, no multiple inheritance of implementation | JSF AV 178 to 182 | `lint:core`, `misc-multiple-inheritance`, `cppcoreguidelines-pro-type-static-cast-downcast`, `-fno-rtti` on the core library |
| C13 | No custom templates (review trigger: allowed only with a marker comment naming the reason). No `std::function` in a hot path; no lambda that captures by reference and outlives the call | JSF AV 101 to 106 | review |
| C14 | No I/O, clock, process, thread, random or logging facilities: the core asks a port (`Clock`, ...). Allowed from `<chrono>`: the duration and time-point types, never `now()` | JSF AV 22, 24, 25 | `lint:core`, and the core library compiles with no Qt include path |
| C15 | `switch` covers every enumerator or has a default; no fallthrough; no implicit enum/int conversion | JSF; Core Guidelines | `-Wswitch`, `-Wimplicit-fallthrough`, `bugprone-switch-missing-default-case` |

Consequences of "std only":

- Text in the core is `std::string` (UTF-8) and `std::string_view`; time is
  `std::chrono` types; collections are `std::vector`, `std::map`,
  `std::unordered_map`, `std::array`, `std::optional`. C++17 has no calendar
  or time-zone support, so week and day boundaries come from the `Clock` port
  or a small civil-date function in the core.
- Qt to standard mapping, fixed up front so each slice converts the same way:

  | Qt | Core |
  | --- | --- |
  | `qint64`, `quint64`, `qsizetype` | `std::int64_t`, `std::uint64_t`, `std::size_t`. Time stays "ms since epoch" in a `std::int64_t` until the time slice, which may wrap it in `std::chrono::sys_time<std::chrono::milliseconds>` |
  | `QString`, `QLatin1String` | `std::string` (UTF-8), `std::string_view` for parameters |
  | `QStringList` | `std::vector<std::string>` |
  | `QVector<T>`, `QList<T>` | `std::vector<T>` |
  | `QHash<K, V>`, `QMap<K, V>` | `std::map` wherever the order reaches output (the report, JSON, CLI text, tests), `std::unordered_map` only where it never does. Iteration order is never relied on from a hash |
  | `QSet<T>` | `std::set<T>`, same rule |
  | `QJsonObject`, `QJsonArray`, `QJsonValue` | not in the core: the core exposes plain structs and the adapter (`cli/`, `mcp/`, `infra/`) builds and parses JSON |
  | `QDate`, `QDateTime`, `QTimeZone` | civil-date helper in the core, or a value from the `Clock` port; zone arithmetic stays at the edge |
  | nullable value | `std::optional<T>` |
  | `QVariant`, `QObject`, signals | not in the core: callbacks are `std::function` or a port method |
  | `tr()` text | not in the core (next point) |

  `std::int64_t` is `long` on Linux and Qt's 64-bit type is `long long`, so
  an adapter that hands one to `QVariant` or `QJsonValue` converts
  explicitly (`static_cast<qlonglong>`).
- Messages shown to a person are not built in the core. `Outcome` carries a
  code and arguments; the edge translates it (`tr()`).
- Callbacks the edges hand to the core (`BatchSink`, `ScanProgress`) must not
  throw. The core library can't unwind, so the edge's callback catches at its
  own boundary (D4). Allocation failure must abort before it can unwind through core
  frames: `main` installs a `std::set_new_handler` that calls `std::abort()`
  before anything else runs, so `bad_alloc` is never thrown. This agrees with
  decision 4.

## 4. The edges (`src/infra`, `src/cli`, `src/mcp`, `src/ui`, `src/runtime.*`, `main.cpp`)

The edges follow C1, C2 and C4 to C15, with the function limits of C4, and the
same review. They differ only where Qt forces it:

- Qt types and headers are allowed (D3), including `Q_OBJECT`, `Q_PROPERTY`,
  `Q_INVOKABLE`, signals and slots, and `new QObject(parent)` where Qt owns the
  child. `qobject_cast` is allowed on `QObject`s. `std::unique_ptr` is for
  non-QObject resources.
- Qt and the standard library can throw (`std::bad_alloc`, and whatever the
  libraries behind SQLite, JSON or process wrappers raise). Our code never
  throws. The only `try`/`catch` is at an adapter boundary, converting to
  `Outcome` (D4). A slot never throws
  ([Qt doc](https://doc.qt.io/qt-6/exceptionsafety.html)).
- Loops over external input need a bound that doesn't depend on the input
  being well formed: a maximum line length and batch size for transcripts, a
  maximum entry count for a directory listing, a timeout on a process. The
  scanner reads gigabytes by design, so its bound is per line and per batch,
  not per file.
- Use the pointer-to-member `connect` form (clazy `old-style-connect`). Scanning
  and listing code uses `QDirIterator` or a worklist, never recursion.
- Moc output is generated code and is excluded from the checks.

Tests under `tests/` are held to the baseline `.clang-tidy` and the compiler
flags, not to the function limits; a test case is a straight sequence.

## 5. Enforcement

### 5.1 Compiler flags

`warnings.pri` already has `-Wall -Wextra -Wpedantic -Wshadow -Wconversion
-Wsign-conversion -Wold-style-cast -Wnon-virtual-dtor -Woverloaded-virtual
-Wcast-align -Wnull-dereference -Wdouble-promotion -Wformat=2
-Wimplicit-fallthrough`. Add, after trying each on the dev compiler and
dropping any that is noisy on Qt headers:

```
-Wcast-qual -Wuseless-cast -Wduplicated-cond -Wduplicated-branches -Wlogical-op
-Wmissing-declarations -Wredundant-decls -Wundef -Wextra-semi
-Wzero-as-null-pointer-constant -Wsuggest-override -Walloca -Wvla
-Wstack-usage=<bytes> -Wframe-larger-than=<bytes>
```

Set the stack limits from a first run and ratchet them down. The core library
adds `-fno-exceptions -fno-rtti` (5.2), and the test and sanitizer builds add
`-D_GLIBCXX_ASSERTIONS`.

### 5.2 The core as a separate build unit

`src/domain` and `src/app` build into a static library (`allot-core`) with its
own qmake project, `core/core.pro`: `QT =`, `CONFIG -= qt`,
`-fno-exceptions -fno-rtti`, the `hardening.pri` flags, and no Qt include path
(`warnings.pri` leaves Qt's include root out for it), so a stray Qt include
fails to compile instead of failing a grep, and a `throw`, `try` or `typeid` in
the core fails to compile too, as does a `dynamic_cast` to a polymorphic
class. GCC still accepts a `dynamic_cast` to an unambiguous base, so
`lint:core` is what bans `dynamic_cast` completely. The root `allot.pro` lists three
projects in order: `core/core.pro`, `app/app.pro` and `tests/allot_tests.pro`;
the app and the tests link `liballot-core.a`, and the shipped artifact is still
the one `allot` binary (`build/app/allot`). Every build task (`build`,
`test`, `lint:cpp`, `lint:compdb`, `test:sanitize`) goes through `allot.pro`,
so the core is built with the same extra flags (`-Werror`, the sanitizers) as
the rest, and `lint:hardening` checks that the core's Makefile has the memory
checks too. The edge sources both binaries share are in `edges.pri`.
`lint:layers` keeps its other rules (nothing outside `runtime.*` includes
`infra/claude/`, and so on).

Allocation failure with `-fno-exceptions`: `main` installs
`std::set_new_handler([] { std::abort(); })` before anything else. The
library's `operator new` calls the handler on failure, so a failed allocation,
in the core or anywhere else, aborts at the point of failure (a core dump
for `coredumpctl`) and never throws `std::bad_alloc` through core frames, which
carry no handling for it. The other library throws that remain
(`std::length_error` from an oversized `reserve`, `std::out_of_range` from
`at()`) are not caught anywhere either, so they end in `std::terminate` and an
abort; the core avoids them by construction (checked indexing and sizes, C2,
C9), and `_GLIBCXX_ASSERTIONS` aborts on a violated precondition. The unit tests
do not install the handler: a test that exhausted memory would be a failure
either way.

### 5.3 clang-tidy, clazy, cppcheck

All three run inside `mise run lint` (as `lint:tidy`, `lint:clazy`,
`lint:cppcheck`) and in CI. Any finding is an error.

clang-tidy keeps the root `.clang-tidy`. For the whole of `src/`, core and
edges alike, `src/.clang-tidy` enforces `readability-function-size` (60 lines,
5 parameters, nesting 4, 50 statements, 15 branches) and
`readability-function-cognitive-complexity` (25); `tests/` keeps the root
profile, which has neither. `readability-avoid-nested-conditional-operator`
stays off in the root for now. `src/domain/.clang-tidy` and `src/app/.clang-tidy` inherit the root
(`InheritParentConfig: true`) and add the core-only checks:

```yaml
InheritParentConfig: true
Checks: >
  misc-no-recursion,
  cppcoreguidelines-avoid-goto,
  cppcoreguidelines-no-malloc,
  cppcoreguidelines-owning-memory,
  cppcoreguidelines-pro-bounds-avoid-unchecked-container-access,
  bugprone-exception-escape,
  bugprone-unused-return-value,
  bugprone-unchecked-optional-access,
  bugprone-assert-side-effect,
  bugprone-switch-missing-default-case,
  misc-multiple-inheritance
CheckOptions:
  bugprone-assert-side-effect.AssertMacros: ALLOT_EXPECT
```

Confirm each name exists in the pinned clang, and the merged set with
`clang-tidy --list-checks` on a core file, before relying on it. A child can't
un-disable a parent's `-check` except by listing the check again after it.
`cppcoreguidelines-owning-memory` works in the core because no Qt parent-child
`new` happens there. `lint:tidy` already requires a reason comment for every
`-name` in the root `Checks:`; extend that to every `.clang-tidy` under `src/`.

clazy runs as `clazy-standalone` over the compilation database
(`lint:clazy`). Any warning fails the task. The set:

- Levels 0, 1 and 2, all of them. Level 2 is not quiet on this code, but every
  hit it found was a real defect or a mechanical fix, so none is left out
  except the one below.
- From the manual level, the checks that find a defect or a missed
  optimisation without guessing: `assert-with-side-effects`,
  `container-inside-loop`, `ifndef-define-typo`, `isempty-vs-count`,
  `qbytearray-conversion-to-c-style`, `qhash-with-char-pointer-key`,
  `qrequiredresult-candidates`, `qstring-varargs`, `qt-keywords` (`Q_EMIT`,
  `Q_SIGNALS`, `Q_SLOTS`: the keyword macros are not ours to claim),
  `qvariant-template-instantiation`, `raw-environment-function`,
  `reserve-candidates` (C3: containers `reserve` up front),
  `sanitize-inline-keyword`, `signal-with-return-value`, `thread-with-slots`,
  `tr-non-literal`, `unexpected-flag-enumerator-value`, `unneeded-cast`,
  `unused-result-check`, `use-arrow-operator-instead-of-data`,
  `use-chrono-in-qtimer`, `used-qunused-variable`.

Left out, each with its reason (these are check exclusions, not deviations
from the standard, because the check measures something the standard does not
ask for):

| Check | Reason |
| --- | --- |
| `qstring-allocations` (level 2) | It wants every `QString` built from a literal wrapped in `QStringLiteral`, `QLatin1String` or `u"..."_s`: about 1,500 call sites, most of them test data and the `tr()` and JSON keys of the adapters. The cost it removes is one small allocation per call on a cold path, the rewrite buries the text, and the core is leaving `QString` for `std::string` anyway. It also crashes on some of our sources ("Can't calculate source location") |
| `detaching-member` (manual) | Its own documentation says it "reports too many false positives": it flags every `operator[]`, `begin()` and `find()` on a container member, including the ones that write (`hash[key] += x`), which have to detach. The two read-only hits it found were fixed (`.value()`) before it was left out |
| `-Wno-variadic-macro-arguments-omitted` | Not a clazy check: clang's pedantic complaint about Qt's own `QSKIP("reason")` in the tests. GCC, which builds allot, accepts it |

cppcheck 2.22 comes from mise (`conda:cppcheck`), so the version is the same
everywhere. `lint:cppcheck` runs

```
cppcheck src --std=c++17 --library=qt -I src -D<Qt module macros> \
  --enable=warning,style,performance,portability --inline-suppr \
  --error-exitcode=1 --cppcheck-build-dir=build/cppcheck
```

with `--inconclusive` off, so only findings cppcheck is sure of count. Qt's
own headers are not parsed (cppcheck can't read them without the compiler's
predefined macros), so `--library=qt` supplies the Qt types and macros and a
few `-D` flags the module macros; `src/` is the whole scope, and moc and qrc
output is not under it, so nothing is suppressed. No `--suppress`, and no
`cppcheck-suppress` comment in the tree.

clazy is a clang plugin built against the system LLVM and Qt, so it is a
system package (`clazy`) like clang-tidy; the CI image installs it. cppcheck
needs nothing but mise.

### 5.4 Assertions

One macro in `src/domain/contract.h`, the only macro in the core (D2):

```cpp
// Aborts with the condition, file and line when it doesn't hold, in every build.
#define ALLOT_EXPECT(cond) \
    (static_cast<bool>(cond) ? void() : allot::contractViolated(#cond, __FILE__, __LINE__))
```

`contractViolated` is `[[noreturn]]`, defined in `src/domain/contract.cpp`,
prints one line (`allot: assertion failed: <cond> (<file>:<line>)`) to stderr
and calls `std::abort()`. The header itself includes nothing. There is no release variant and no switch: a violated
assertion means the program's own state is wrong, and continuing risks
corrupting the user's budget data. systemd restarts the daemon and
`coredumpctl` keeps the core file.

What an assertion is for, and what it is not:

- For: preconditions a caller must meet (a port reference that is valid, an
  index in range, input already sorted), invariants after a step (totals add
  up, a window id is known), and postconditions that catch a wrong
  implementation.
- Not for: validating data from outside the process (a percent typed by a
  user, a line in a transcript, a file's contents). That returns `Outcome`. The
  edges never reach an assertion by passing bad external data.
- Side-effect free (`bugprone-assert-side-effect`), and meaningful. A reviewer
  rejects a tautology (`x == x`, `size() >= 0` on an unsigned, a check the
  line above just made, a condition the type already guarantees).
- Each assertion gets a test that violates it, run in a forked child because
  it aborts: `runForDeath` in `tests/death.h` returns whether the child
  aborted and what it wrote to stderr.

Before adding an assertion, trace its inputs back to where they come from. A
value from a transcript, a reading, a stored row or fit, a file, the clock or
the user is outside data, however many functions it has passed through; it is
validated at the edge or turned into an `Outcome`, never asserted. What may be
asserted is what the program itself guarantees: an argument the caller builds
from its own state (a size, an index, a provider's declared window), an
invariant of a class or of the step before, and a postcondition of the
function's own work (what it keeps, never loses or leaves unordered). When a
precondition can be broken by a caller, the test that breaks it runs in a
forked child (`runForDeath`).

Density, counted by `lint:assertions` (`.mise/tasks/lint/assertions`):

- Scope: function and member-function definitions in `src/domain` and
  `src/app`, headers and sources, excluding generated code and anything under
  `tests/`.
- A function is non-trivial when its body has more than 5 lines holding code:
  a line counts when it has a token other than `{`, `}` or `;`, so blank lines,
  comment-only lines and lines of braces don't. Accessors, forwarding calls and
  constructors that only initialise members fall below that.
- The measure is the count of `ALLOT_EXPECT` uses in non-trivial functions
  divided by the number of non-trivial functions. The script prints per-file
  figures, the functions with none and the overall density. It fails below 2.0
  and is part of `mise run lint`, so CI runs it; `ALLOT_ASSERTIONS_GATE=0`
  only reports, to work towards the target on a branch.
- The script reads function extents and uses from the compiler's AST
  (`clang-query` dumping every function definition in the core over the
  compilation database), not a regex, so the count follows the definitions.
  The code lines come from clang's lexer (`-Xclang -dump-raw-tokens`), so
  comment delimiters inside string literals, raw strings and macros need no
  special cases; `mise run test-assertions` checks the counting against the
  fixtures in `tests/assertions/`. A use is a call to `contractViolated`, which is what the macro expands to. A
  lambda belongs to the function that contains it.

The target is an average, as in Power of Ten; it does not excuse a function
whose preconditions are plainly unstated.

### 5.5 Dynamic checking

`mise run test:sanitize` runs the tests and daemon and MCP server soaks under
ASan and UBSan and is part of CI. TSan for the daemon's threads is a later step. These cover
the part of CERT and Power of Ten (bounds, lifetime, overflow) that no static
check proves.

`mise run test:memory` gates the memory of the MCP server and the daemon and
is part of CI. The MCP server lives as long as an agent session and the daemon
as long as the login, and each request or tick reads weeks of history. The
gate seeds a history of at least 290,000 messages and runs both over it. It
fails if a fresh process is bigger than its ceiling, if its resting size
(private memory, Pss_Anon plus Swap, sampled between requests and ticks) is
more than a bound over its start, if that grows after warm-up, or if its peak
is over a bound. The peak is the kernel's high-water mark of resident pages
(`VmHWM`) less the file-backed ones (`RssFile`): a burst inside one request is
invisible to sampling, and a freed heap is not a returned one, so a process
that read the history and gave it back sits small and has a large peak. The
bounds and what they were measured at are in the task's header
(`.mise/tasks/test/memory`); an older build runs through the same gate with
`ALLOT_BIN`, to show that it fails. A bound may be lowered freely when the
numbers improve. It may be raised only with the maintainer's explicit
approval, never to make a change pass. `mise run measure:mcp` prints the
curve. A change that makes a long-lived process keep what a request or tick
built (a cache with no bound or eviction, a per-call object that is never
freed, an ever-growing list or log, a vector of messages) is a defect even if
the gate still passes on its data: review for it (C3, D1), and call
`releaseFreedMemory()` (`src/infra/system/heap.h`) when a long-lived loop
finishes a unit of work.

### 5.6 `lint:core`

`mise run lint:core` (`.mise/tasks/lint/core`, in `mise run lint`) checks the
rules of section 3 that need no judgment, over every `.h` and `.cpp` in
`src/domain` and `src/app`. Nothing is matched against source text. The lexer
rules read clang's token stream (`-Xclang -dump-raw-tokens`,
`.mise/core-scan.awk`), so a `throw` in a comment, a string or a raw string is
not a `throw`; the two AST rules use `clang-query`. Every finding is
`file:line: rule: message`, and any finding fails.

| Rule | Fails on | Engine |
| --- | --- | --- |
| C1 | `goto`, `setjmp`, `longjmp`, `<csetjmp>` | tokens |
| C2 | a `while` or `do` statement with no `loop bound:` comment on its line or in the comment-only lines right above it | AST (the statements) and tokens (the comments) |
| C3 | `new`, `delete` (a `= delete` is fine), `unique_ptr`, `shared_ptr`, `weak_ptr`, `auto_ptr`, `make_unique`, `make_shared`, `malloc`, `calloc`, `realloc` | tokens |
| C7 | a function or method declaration that returns `bool`, a pointer, `std::optional` or `Outcome` and is not `[[nodiscard]]`. `Outcome` is itself `[[nodiscard]]`, which covers every function returning it. Overrides, operators, constructors and lambdas are skipped | AST |
| C8 | any directive but `#include`, `#pragma once` and the `#define ALLOT_EXPECT` | tokens |
| C9 | `reinterpret_cast`, `const_cast`, `qobject_cast`, `<cstdarg>` | tokens |
| C11 | `throw`, `try`, `catch`, `<exception>`, `<stdexcept>` | tokens |
| C12 | `dynamic_cast`, `typeid`, `<typeinfo>`, `<typeindex>` | tokens |
| C14 | the banned list below | tokens |

C14's banned list. Headers: `<iostream>`, `<istream>`, `<ostream>`,
`<fstream>`, `<cstdio>`, `<stdio.h>`, `<filesystem>`, `<thread>`, `<mutex>`,
`<shared_mutex>`, `<condition_variable>`, `<future>`, `<random>`, `<ctime>`,
`<time.h>`, `<unistd.h>`, `<fcntl.h>`, `<dirent.h>`, `<csignal>`,
`<signal.h>`, `<syncstream>`, `<sys/...>`; Qt's `QFile`, `QDir`, `QFileInfo`,
`QSaveFile`, `QDirIterator`, `QTemporaryFile`, `QTemporaryDir`, `QProcess`,
`QStandardPaths`, `QFileSystemWatcher`, `QSettings`, `QIODevice`,
`QTextStream`, `QDebug`, `QLoggingCategory`, `QThread`, `QThreadPool`,
`QMutex`, `QWaitCondition`, `QSemaphore`, `QTimer`, `QElapsedTimer`,
`QRandomGenerator`, `QSocketNotifier`, `QDBus*`, `QLocalSocket`, `QSql*`,
`QNetwork*`, `QtConcurrent`, `QFuture*` and the module headers `<QtCore>`,
`<QtSql>`, `<QtNetwork>`, `<QtConcurrent>`, `<QtDBus>`, `<QtGui>`, `<QtQml>`,
`<QtQuick>`, `<QtWidgets>`. Names: `fopen`, `freopen`, `fdopen`, `popen`,
`fread`, `fwrite`, `fgets`, `fputs`, `fgetc`, `fputc`, `puts`, `gets`,
`putchar`, `getchar`, `printf`, `fprintf`, `vprintf`, `vfprintf`, `dprintf`,
`scanf`, `fscanf`, `vscanf`, `stdin`, `stdout`, `stderr`, `cout`, `cerr`,
`clog`, `cin`, `ifstream`, `ofstream`, `fstream`, `qDebug`, `qInfo`,
`qWarning`, `qCritical`, `qFatal`, `currentDateTime`, `currentDateTimeUtc`,
`currentMSecsSinceEpoch`, `currentSecsSinceEpoch`, `random_device`, the Qt
classes above, `std::getenv`, `std::system`, `std::rand`, `std::srand`,
`std::time`, `std::clock`, and a qualified `::now()` call (a clock read; a
port's `now()` called on an object is fine). The one exemption is
`src/domain/contract.cpp`, which writes the assertion message, and
`allot::diagnose` lines, to stderr just before the process goes on or aborts
(D2).

A directive's own line is not searched for names, so an `#include` is judged
once, as a header.

Not machine-checked, and why:

- C2 checks that the bound is *stated*; whether it is the right bound is a
  review question. Counted `for` and range-for loops are not checked: whether a
  `for` is "counted" is a judgment (a `for (;;)` or a condition that is not
  over the induction variable would need data-flow analysis).
- C3's per-sample allocation rule and `reserve` up front, and C13 (custom
  templates, `std::function` in a hot path, a capturing lambda that outlives
  the call), stay with review.
- C12's downcasting `static_cast` is `cppcoreguidelines-pro-type-static-cast-downcast`.
  `-fno-rtti` and `-fno-exceptions` are the `allot-core` library's compiler
  flags (5.2).
- C7 "the result is used" is the compiler (`-Wunused-result`, from
  `[[nodiscard]]`) and clang-tidy's `bugprone-unused-return-value` with the
  project's result types (`Outcome`, `std::optional`; a deliberate ignore is
  `static_cast<void>`); `modernize-use-nodiscard` runs everywhere from the root
  config. `cppcoreguidelines-owning-memory` is on in the core (the root switches
  it off for Qt's parent-child ownership, which the core has none of).
- The `NOLINT`/`cppcheck-suppress` rule for numbered deviations stays with
  review (CodeRabbit flags it).

`mise run test-lint-core` proves each rule fires: `tests/lint-core/` holds each
banned construct once, beside the same words in comments, strings, raw
strings, `= delete`, overrides and bounded loops, which must stay quiet, and
`expected.txt` is the exact list of findings. A fixture named `*.lex.cpp` is only
lexed, so it may include headers that don't exist.

### 5.7 MISRA C++:2023 alignment

No free tool checks MISRA C++:2023 by name: clang-tidy has no `misra-*`
module, and cppcheck's MISRA addon is for C and needs rule texts you licence
(cppcheck Premium covers C++:2023). The alignment is by topic, using the free
checks that cover it, so a reviewer holding the document can audit each row.

| MISRA C++:2023 topic | Covered by |
| --- | --- |
| Language version (C++17), no undefined or critical unspecified behaviour | `-std=c++17 -Wpedantic`, UBSan/ASan, `clang-analyzer-*`, cppcheck |
| Unused return values | C7 |
| Casts: C-style, `reinterpret_cast`, removing `const` | C9, `-Wold-style-cast -Wcast-qual` |
| Recursion; `goto` | C1 |
| Dynamic memory, manual management | C3 (D1) |
| Exceptions | C11 (D4) |
| Preprocessor, function-like macros | C8 (D2) |
| Pointers, arrays, bounds | C9, `cppcoreguidelines-pro-bounds-*`, `_GLIBCXX_ASSERTIONS` |
| `switch` structure, fallthrough | C15 |
| Unreachable code, invariant conditions, dead stores | `-Wunreachable-code`, `bugprone-*`, `misc-redundant-expression`, cppcheck |
| Initialisation and scope | C6, `cppcoreguidelines-init-variables` |
| Inheritance, virtual functions, RTTI | C12, `-Wsuggest-override` |
| Standard library use (`<cstdio>`, `abort`, `getenv`, ...) | C14 |

The rule-number column is filled in once the maintainer holds the document
(section 7). Topics no free check reaches are listed there as open.

### 5.8 Where each Power of Ten rule is checked

| P10 | Compiler | clang-tidy / clazy / cppcheck | Scripts and other |
| --- | --- | --- | --- |
| R1 control flow | | `misc-no-recursion`, `cppcoreguidelines-avoid-goto` | `lint:core` |
| R2 loop bounds | | `bugprone-infinite-loop` | `lint:core` (`loop bound:`), review |
| R3 heap after init | `-Walloca -Wvla` | `cppcoreguidelines-no-malloc`, `-owning-memory`, `performance-*`, clazy | `lint:core`, ASan, review of D1 |
| R4 function size | `-Wframe-larger-than` | `readability-function-size`, cognitive complexity | |
| R5 assertions | | `bugprone-assert-side-effect` | `lint:assertions`, review for tautologies |
| R6 scope | `-Wshadow` | `misc-const-correctness`, `cppcoreguidelines-avoid-non-const-global-variables` | |
| R7 return values | `-Wunused-result` via `[[nodiscard]]` | `bugprone-unused-return-value`, `modernize-use-nodiscard`, `lint:core` | |
| R8 preprocessor | `-Wundef` | `cppcoreguidelines-macro-usage` | `lint:core` |
| R9 pointers | `-Wold-style-cast -Wcast-align -Wcast-qual` | `cppcoreguidelines-pro-type-*`, `-pro-bounds-*` | `lint:core` |
| R10 warnings | `-Wall -Wextra -Werror` | `WarningsAsErrors: '*'`, cppcheck, clazy | sanitizers |

## 6. Deviations

A deviation is a numbered entry here with its rule, scope, reason and risk
control. A `NOLINT(check): D<n>, reason` (or `cppcheck-suppress id // D<n>`)
on one line refers to it. An entry exists only once the maintainer has merged
it; a new one arrives in its own pull request, and CodeRabbit flags a
suppression that names a number `master` doesn't have. Keep the list short:
a deviation that stops being needed is deleted.

**D1. Dynamic allocation after initialisation.**
Rule: Power of Ten R3, JSF AV 206, MISRA's dynamic-memory rules. Scope: core.
Reason: the number of projects, models, accounts and windows is not known at
start-up, so the containers that hold them can't be sized then. Risk control:
the core allocates after initialisation only in proportion to the number of
projects, models, accounts and windows, never to the length of the history;
nothing holds per-message data (a report folds each message as the reader hands
it over, `UsageReader::forEachMessage`); no `new`/`delete`/smart pointers;
owning containers are standard containers; the memory gate (`mise run
test:memory`: resting size and peak, over at least 290,000 messages) enforces
it, and ASan and the daemon soak watch for growth.

**D2. The `ALLOT_EXPECT` macro.**
Rule: P10 R8, MISRA's function-like-macro rule. Scope: `src/domain/contract.h`
and its uses. Reason: C++17 has no `std::source_location`, so the macro is the
one way to report the condition text, file and line. Risk control: it is the
only macro in the core; its argument is evaluated once and must be side-effect
free (`bugprone-assert-side-effect`).

**D3. Qt types and Qt's macros at the edges.**
Rule: the std-only rule (C14) and, for `new QObject(parent)`, C3 and
`cppcoreguidelines-owning-memory`. Scope: `src/infra`, `src/cli`, `src/mcp`,
`src/ui`, `src/runtime.*`, `main.cpp`. Reason: the libraries the adapters wrap
are Qt's; `Q_OBJECT`, `Q_PROPERTY`, `Q_INVOKABLE` and signal/slot syntax are
macros moc needs, and Qt owns a child created with a parent. Risk control:
ownership by parent only, one conversion layer per port, nothing Qt-typed
crosses into the core, moc output excluded from checks.

**D4. Exceptions at the adapter boundary.**
Rule: C11, MISRA's exception rules. Scope: the edges. Reason: Qt and the
standard library can throw (`bad_alloc`, library errors) and the core can't
unwind. Risk control: our code never throws; a `try`/`catch` exists only at an
adapter boundary and converts to `Outcome`; callbacks into the core don't
throw; no `catch (...)` that swallows without converting.

Not deviations, because the standards allow them: early return (Power of Ten
and MISRA C++:2023 don't require a single exit), pointer-to-member `connect`.

## 7. Pending for the maintainer

- A copy of MISRA C++:2023 (single-user licence). With it: fill the rule
  numbers in 5.7, and list the topics no free check reaches.
- A qualified checker, if a compliance claim is wanted. Commercial options that
  cover MISRA C++:2023: Cppcheck Premium, Axivion, Polyspace, Helix QAC,
  Parasoft, Klocwork, SonarQube Enterprise. Until then the project claims
  "aligned with MISRA C++:2023 by topic, checked by clang-tidy, clazy and
  cppcheck", never "compliant".

## 8. Adoption plan

In order; each step is its own pull request and turns its checks on when it
lands. Every pull request that turns on a standard rule also updates
`.coderabbit.yaml`, so reviews enforce the rule too.

1. Move the core to `std::` in slices, each its own always-green pull
   request with no behaviour change, with the conversion in each adapter.
   `lint:std-core` compiles every core file and header with no Qt on the
   include path, which is what keeps the core std-only; the migration list
   is gone.
   1. Integers: `qint64` becomes `std::int64_t` everywhere, `lint:std-core`
      and the mapping table above.
   2. Time and the week rules: `Weeks`, `WeekRequest`, `Clock`.
   3. Leaf value types with text (`Tokens`, `Message`, `Reading`,
      `WindowSpec`, `Prices`, `ProviderInfo`, `Account`, `Outcome`), their
      ports (`UsageStore`, `ScanLedger`, `FitCache`, `NotificationLog`,
      `BudgetStore`, ...) and the fakes together, since the text types are
      shared by all of them.
   4. Provider sources and `Integration`, `Shares`, `Fit`.
   5. Report types: the report and week report become plain structs, and the
      JSON they build moves to the adapters.
   6. Services: calibration, attribution, budget rules and history, week,
      reading, sync, session, notification, report.
   7. Remove Qt from the core's include path: `lint:std-core` builds each core
      file and header without it, and the pending list is deleted. Done. The
      separate `allot-core` library (step 2) added `-fno-exceptions
      -fno-rtti`.
2. Build `src/domain` and `src/app` as the `allot-core` static library with
   `-fno-exceptions -fno-rtti` and no Qt include path; add the
   core `.clang-tidy` files; turn the 60-line, parameter, nesting and
   complexity limits on for the core. The library is done (5.2: `core/core.pro`,
   linked into the app and the tests, enforced by the compiler); the core
   `.clang-tidy` files and the size limits are still to come.
3. Add `ALLOT_EXPECT`, `contract.h`, the death-test helper, and
   `lint:assertions`; add assertions function by function (by area, one or
   two PRs) until the average reaches 2.0, then make the script fail CI. Done:
   the core is at 2.2 over 93 functions, and the gate is on (`lint:assertions`
   is part of `lint`). An assertion states what the function relies on of its
   own callers or of its own state; what comes from outside (transcripts,
   readings, files, the database, the clock, the user) is checked at the edge
   or returns `Outcome`, and a reviewer asks of each new assertion whether
   outside data can trip it.
4. Add `lint:clazy` and `lint:cppcheck` to `mise run lint`, the CI image and
   CONTRIBUTING.md; fix or document what they find. Done: 5.3 lists the checks
   and what is left out.
5. Turn the function-size and complexity limits on for the edges; split the
   functions over them. Done: `src/.clang-tidy` enforces them for all of `src/`
   with no deviation. The extra compiler flags (5.1) are separate.
6. MISRA checker and rule-number mapping: pending the maintainer's purchase
   (section 7).

## 9. Changing the rules

The rules and the gates that enforce them are the maintainer's to change, not
an agent's and not a contributor's to relax so a build passes. A commit that
touches one carries a trailer that dates the maintainer's approval and names
the change approved, in the committer's words (it never quotes the maintainer):

    Standards-Approved: maintainer, <YYYY-MM-DD>: <the change approved>

That covers a deviation (a `D<n>` entry) or a table of rules in this document,
any `.clang-tidy`, `.clang-format` or `.qmllint.ini`, the lint and test gates
in `.mise/tasks/lint*`, `.mise/tasks/test/` and `.mise/tasks/test-*`, `.coderabbit.yaml`, and the git
hooks. `mise run lint:standards` checks it: the commit-msg hook (see
CONTRIBUTING.md) refuses the commit, and CI refuses the pull request if any
commit lacks the trailer. The check cannot know the approval is real; the
trailer puts the claim in the log, where review can see it. Never raise a
limit, add a deviation or switch a check off to make a build pass: ask first.
