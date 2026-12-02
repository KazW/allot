#include "domain/contract.h"

#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>

namespace allot {
void diagnose(const char *message) { static_cast<void>(std::fputs(message, stderr)); }

// Writes the diagnostic in pieces: building one string could allocate, and an
// allocation failure here would abort without the condition and location.
void contractViolated(const char *condition, const char *file, int line) {
    // The line number as text, built backwards from the end of a stack buffer.
    std::array<char, 16> digits{};
    std::size_t at = digits.size() - 1;  // digits.back() stays '\0'
    unsigned remaining = line > 0 ? static_cast<unsigned>(line) : 0U;
    for (int place = 0; place < 10 && (place == 0 || remaining != 0U); ++place) {
        --at;
        digits.at(at) = static_cast<char>('0' + (remaining % 10U));
        remaining /= 10U;
    }
    static_cast<void>(std::fputs("allot: assertion failed: ", stderr));
    static_cast<void>(std::fputs(condition, stderr));
    static_cast<void>(std::fputs(" (", stderr));
    static_cast<void>(std::fputs(file, stderr));
    static_cast<void>(std::fputs(":", stderr));
    static_cast<void>(std::fputs(&digits.at(at), stderr));
    static_cast<void>(std::fputs(")\n", stderr));
    std::abort();
}
}  // namespace allot
