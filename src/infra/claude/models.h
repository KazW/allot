#pragma once

#include <string>

namespace ClaudeModels {
// The model family a response is priced as: opus, sonnet, haiku, fable, or
// other, with "-fast" appended for fast mode, which costs more per token.
std::string family(const std::string &model, const std::string &speed = {});
}
