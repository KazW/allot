#include "runtime.headless.h"

#include <string>
#include <string_view>

// The same ids and names as the providers' own declarations
// (infra/claude/provider.cpp, infra/agy/provider.cpp), which need Qt.
std::string_view headlessDefaultProvider() { return "claude"; }

std::string headlessProviderName(const std::string &id) {
    if (id == "claude")
        return "Claude Code";
    if (id == "agy")
        return "Antigravity";
    return id;
}
