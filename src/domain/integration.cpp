#include "domain/integration.h"

#include <algorithm>
#include <string>

const SetupPart *SetupStatus::part(const std::string &id) const {
    const auto found = std::find_if(parts.cbegin(), parts.cend(), [&id](const SetupPart &p) { return p.id == id; });
    return found != parts.cend() ? &*found : nullptr;
}

bool SetupStatus::connected() const {
    return !parts.empty() && std::all_of(parts.begin(), parts.end(), [](const SetupPart &p) { return p.done; });
}
