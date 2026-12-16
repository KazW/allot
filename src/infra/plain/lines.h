#pragma once

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <string>

// Reading a transcript a line and a batch at a time, so that how much memory
// and time it takes doesn't depend on how long the file or a line in it is.
namespace Plain {
// A line longer than this is skipped, whole.
constexpr std::size_t MaxLine = std::size_t{4} * 1024 * 1024;
// A batch ends once this much was read without finding anything to put in it,
// so that how far the scan got is stored now and then.
constexpr std::int64_t BatchBytes = std::int64_t{32} * 1024 * 1024;

enum class Line : std::uint8_t {
    Complete,
    Oversize,  // read through to its newline; only its start is kept
    Partial,   // no newline yet: it is still being written
    End,
    Unreadable,  // the file couldn't be read any further
};

// The next line without its newline, and how many bytes it takes in the file.
Line nextLine(std::istream &file, std::string &line, std::int64_t &length);
}
