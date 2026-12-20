#pragma once

#include <string>
#include <string_view>
#include <vector>

// The skills the headless allot carries: how an agent uses it, as Markdown
// that is part of the program, so reading one needs no hub and no file.
namespace Headless {
struct Skill {
    std::string name;         // from the front matter, as the description is
    std::string description;  // a line
    std::string content;      // the whole Markdown, front matter included
};

// A skill as its Markdown declares it.
[[nodiscard]] Skill skillIn(std::string_view markdown);

// Every skill, by name.
[[nodiscard]] std::vector<Skill> skills();

// `name<TAB>description`, a line each.
[[nodiscard]] std::string skillsText(const std::vector<Skill> &list);

// [{"name", "description"}...]
[[nodiscard]] std::string skillsJson(const std::vector<Skill> &list);

// {"name", "description", "content"}
[[nodiscard]] std::string skillJson(const Skill &skill);

// The Markdown of each of skills/*.md (skilltexts.cpp, which is generated).
[[nodiscard]] std::vector<std::string_view> skillTexts();
}
