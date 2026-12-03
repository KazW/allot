#pragma once

#include "contract.h"

// A function defined in a header is counted from the header's own tokens.
inline int inlineHeader(int x) {
    ALLOT_EXPECT(x >= 0);
    const char *url = "http://example.test/*";
    const char *tail = "*/";
    static_cast<void>(tail);
    static_cast<void>(url);
    return x;
}
