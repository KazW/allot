#include "infra/claude/models.h"

#include "infra/plain/text.h"

#include <string>

namespace ClaudeModels {
std::string family(const std::string &model, const std::string &speed) {
    const std::string m = Plain::lower(model);
    std::string family = "other";
    for (const char *name : {"fable", "opus", "sonnet", "haiku"}) {
        if (Plain::contains(m, name)) {
            family = name;
            break;
        }
    }
    return speed == "fast" ? family + "-fast" : family;
}
}
