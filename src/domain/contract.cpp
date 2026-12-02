#include "domain/contract.h"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace allot {
void contractViolated(const char *condition, const char *file, int line) {
    const std::string message =
        std::string("allot: assertion failed: ") + condition + " (" + file + ":" + std::to_string(line) + ")\n";
    static_cast<void>(std::fputs(message.c_str(), stderr));
    std::abort();
}
}  // namespace allot
