// clang-format off
// Inputs for lint:core (mise run test-lint-core). Nothing in this file may be
// reported: the words the rules ban appear only where the lexer says they are
// not code. Not compiled into anything.
#include <string>
#include <chrono>
#include "clean.h"

// throw, try, catch, dynamic_cast, typeid, new, delete, printf, fopen, goto.
/* a block comment: throw new std::unique_ptr, std::cout, #include <iostream>
   std::chrono::system_clock::now() */
const char *text = "throw try catch new delete dynamic_cast typeid printf(\"x\") #include <fstream>";
const char *raw = R"x(
throw; // new
#define X 1
)x";

struct NoCopy {
    NoCopy(const NoCopy &) = delete;
    NoCopy &operator=(const NoCopy &) = delete;
};

struct Port {
    virtual ~Port() = default;
    [[nodiscard]] virtual bool ready() = 0;
};
struct Impl : Port {
    bool ready() override { return true; }  // an override takes the base's attribute
};

int boundedAbove(int n) {
    int i = 0;
    // loop bound: n
    // (a second comment line between the bound and the loop)
    while (i < n) ++i;
    do { ++i; } while (i < 3);  // loop bound: three
    return i;
}
