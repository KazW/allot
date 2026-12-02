#pragma once

#include <QStringList>
#include <cstdint>

// Everything allot does without a window. Each command prints for people by
// default and JSON with --json, exits 0 on success and 1 on failure, and
// writes errors to stderr, so agents and scripts can drive it.
namespace Cli {
// True when args (without the program name) name a command that needs no
// display; main() then skips the GUI entirely.
bool handles(const QStringList &args);
int run(const QStringList &args);
// Compact token counts: 950, 12K, 3.4M, 1.2B.
QString tokens(std::int64_t count);
}
