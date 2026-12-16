#include "infra/agy/models.h"

#include "infra/plain/text.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iostream>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {
bool isEffort(const std::string &word) {
    static constexpr std::array<std::string_view, 6> efforts{"minimal", "low", "medium", "high", "xhigh", "max"};
    return std::find(efforts.begin(), efforts.end(), word) != efforts.end();
}

bool isVersion(const std::string &word) {
    return word.front() != '.' && word.find_first_not_of("0123456789.") == std::string::npos;
}

// The words of an id after its vendor, with the effort and the version numbers
// taken off: "claude-opus-5-5-medium" is {"opus"}.
std::vector<std::string> words(const std::string &model) {
    std::vector<std::string> parts;
    std::size_t from = 0;
    // loop bound: the dashes in the id
    while (from <= model.size()) {
        const std::size_t dash = std::min(model.find('-', from), model.size());
        if (dash > from)
            parts.push_back(model.substr(from, dash - from));
        from = dash + 1;
    }
    if (!parts.empty())
        parts.erase(parts.begin());
    if (!parts.empty() && isEffort(parts.back()))
        parts.pop_back();
    parts.erase(std::remove_if(parts.begin(), parts.end(), isVersion), parts.end());
    return parts;
}

// A group nobody has met is worth a line in the log, once.
std::string other(const std::string &model) {
    static std::mutex lock;
    static std::set<std::string> told;
    const std::lock_guard<std::mutex> locker(lock);
    if (told.insert(model).second)
        std::cerr << "allot: agy model " << model << " is in no known quota group; no window counts it\n";
    return "other-" + model;
}
}

namespace AgyModels {
std::string family(const std::string &model) {
    const std::string id = Plain::lower(model);
    const std::vector<std::string> rest = words(id);
    if (Plain::startsWith(id, "gemini-")) {
        if (Plain::contains(id, "orchestrator"))
            return "gemini-orchestrator";
        return rest.empty() ? "gemini" : "gemini-" + rest.front();
    }
    if (Plain::startsWith(id, "claude-") || Plain::startsWith(id, "gpt-"))
        return "3p-" + (rest.empty() ? id.substr(0, id.find('-')) : rest.front());
    return other(id);
}

std::string group(const std::string &name) {
    if (Plain::startsWith(name, "gemini"))
        return "gemini";
    return Plain::startsWith(name, "3p-") ? "3p" : "";
}
}
