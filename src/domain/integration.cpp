#include "domain/integration.h"

#include <algorithm>
#include <string>

const SetupPart *SetupStatus::part(const std::string &id) const {
    for (const SetupPart &p : parts)
        if (p.id == id)
            return &p;
    return nullptr;
}

bool SetupStatus::connected() const {
    return !parts.empty() && std::all_of(parts.begin(), parts.end(), [](const SetupPart &p) { return p.done; });
}
