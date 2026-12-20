#pragma once

#include <string>
#include <string_view>
#include <vector>

// The skills the headless allot carries: how an agent uses it, as Markdown
// that is part of the program, so reading one needs no hub and no file.
namespace Headless {
struct Skill {
    // The name and the one-line description come from the Markdown's front matter.
    std::string name;
    std::string description;
    // The content is the whole Markdown, so it includes the front matter.
    std::string content;
};

// Reads a skill from its Markdown; a field the front matter doesn't have is empty.
[[nodiscard]] Skill skillIn(std::string_view markdown);

// Returns every skill the program carries, sorted by name.
[[nodiscard]] std::vector<Skill> skills();

// Writes a line for each skill: `name<TAB>description`.
[[nodiscard]] std::string skillsText(const std::vector<Skill> &list);

// Writes the list as JSON: [{"name", "description"}...].
[[nodiscard]] std::string skillsJson(const std::vector<Skill> &list);

// Writes one skill as JSON: {"name", "description", "content"}.
[[nodiscard]] std::string skillJson(const Skill &skill);

// Returns the Markdown of each of skills/*.md. The views are of constants, so they
// stay valid; skilltexts.cpp, which defines this, is generated.
[[nodiscard]] std::vector<std::string_view> skillTexts();
}
