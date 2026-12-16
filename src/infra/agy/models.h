#pragma once

#include <string>
#include <string_view>

namespace AgyModels {
// The model family a response is priced and counted as, from the model id the
// picker shows (`<family>-<effort>`, for example gemini-4-neon-high):
//   gemini-<codename>  for Gemini (gemini-neon, gemini-orchestrator), effort
//                      and version dropped;
//   3p-<name>          for the third-party models agy also offers (3p-opus,
//                      3p-gpt), which have a quota group of their own;
//   other-<id>         for anything else, which no window counts.
std::string family(const std::string &model);
// Which quota group a family counts against: "gemini", "3p", or empty.
std::string_view group(std::string_view name);
}
