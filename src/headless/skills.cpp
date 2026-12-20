#include "headless/skills.h"

#include "infra/plain/json.h"
#include "infra/plain/text.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace {
// Returns a field of the front matter, which is between the text's first line,
// "---", and the next one. It is empty when there is no such field.
std::string frontMatter(std::string_view markdown, const std::string &field) {
    if (!Plain::startsWith(markdown, "---\n"))
        return {};
    const std::string_view matter = markdown.substr(0, markdown.find("\n---\n"));
    const std::string start = "\n" + field + ": ";
    const std::size_t at = matter.find(start);
    if (at == std::string_view::npos)
        return {};
    const std::string_view value = matter.substr(at + start.size());
    return std::string(value.substr(0, value.find('\n')));
}

// Writes the members that the list and a single skill share in JSON.
std::string nameAndDescription(const Headless::Skill &skill) {
    return R"("name":)" + Plain::jsonString(skill.name) + R"(,"description":)" + Plain::jsonString(skill.description);
}
}  // namespace

namespace Headless {
Skill skillIn(std::string_view markdown) {
    return {frontMatter(markdown, "name"), frontMatter(markdown, "description"), std::string(markdown)};
}

std::vector<Skill> skills() {
    const std::vector<std::string_view> texts = skillTexts();
    std::vector<Skill> all;
    all.reserve(texts.size());
    std::transform(texts.cbegin(), texts.cend(), std::back_inserter(all), skillIn);
    std::sort(all.begin(), all.end(), [](const Skill &a, const Skill &b) { return a.name < b.name; });
    return all;
}

std::string skillsText(const std::vector<Skill> &list) {
    std::string text;
    for (const Skill &skill : list)
        text += skill.name + '\t' + skill.description + '\n';
    return text;
}

std::string skillsJson(const std::vector<Skill> &list) {
    std::string json = "[";
    for (const Skill &skill : list)
        json += (json.size() > 1 ? ",{" : "{") + nameAndDescription(skill) + '}';
    return json + ']';
}

std::string skillJson(const Skill &skill) {
    return '{' + nameAndDescription(skill) + R"(,"content":)" + Plain::jsonString(skill.content) + '}';
}
}
