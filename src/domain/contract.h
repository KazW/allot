#pragma once

// A violated assertion means the program's own state is wrong, so it aborts in
// every build, release included. systemd restarts the daemon and coredumpctl
// keeps the evidence. Not for data from outside the process: that returns an
// Outcome. The condition must be free of side effects. See
// docs/code-standards.md, section 5.4.

namespace allot {
// Prints "allot: assertion failed: <condition> (<file>:<line>)" to stderr and
// calls std::abort().
[[noreturn]] void contractViolated(const char *condition, const char *file, int line);
// Writes one line to stderr. The core has no logging of its own (lint:core bans
// stdio there); this and contractViolated are the only two places that write,
// both in contract.cpp, which lint:core exempts from the I/O rule.
void diagnose(const char *message);
}  // namespace allot

// Aborts with the condition, file and line when it doesn't hold, in every build.
#define ALLOT_EXPECT(cond) (static_cast<bool>(cond) ? void() : allot::contractViolated(#cond, __FILE__, __LINE__))
