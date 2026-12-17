#include "infra/plain/gitorigin.h"

#include "infra/plain/files.h"
#include "infra/plain/text.h"

#include <cstddef>
#include <sstream>
#include <string>
#include <string_view>

namespace Plain {
namespace {
std::string_view trimmed(std::string_view text) {
    constexpr std::string_view Blank = " \t\r\n";
    const std::size_t from = text.find_first_not_of(Blank);
    return from == std::string_view::npos ? std::string_view()
                                          : text.substr(from, text.find_last_not_of(Blank) - from + 1);
}

// The folder with the checkout's git configuration. A linked worktree's .git
// is a file that names its own folder, which names the repository's.
std::string configFolder(const std::string &checkout) {
    std::string dot = checkout + "/.git";
    const std::string pointer = readFile(dot);
    constexpr std::string_view Mark = "gitdir:";
    if (isDirectory(dot) || !startsWith(pointer, Mark))
        return dot;
    const auto from = [](const std::string &folder, std::string_view path) {
        return startsWith(path, "/") ? std::string(path) : folder + "/" + std::string(path);
    };
    const std::string own = from(checkout, trimmed(std::string_view(pointer).substr(Mark.size())));
    const std::string common = readFile(own + "/commondir");
    return trimmed(common).empty() ? own : from(own, trimmed(common));
}

// A value as git reads it: without its quotes, escapes and comment.
std::string configValue(std::string_view text) {
    std::string value;
    std::size_t kept = 0;  // blanks at the end count only inside quotes
    bool quoted = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"') {
            quoted = !quoted;
            kept = value.size();
            continue;
        }
        if (!quoted && (c == '#' || c == ';'))
            break;
        const bool escaped = c == '\\' && i + 1 < text.size();
        value += escaped ? text[++i] : c;
        if (quoted || escaped || (c != ' ' && c != '\t'))
            kept = value.size();
    }
    value.resize(kept);
    return value;
}

// Whether a section's header is origin's: git ignores case in the section's
// name, but not in the remote's, and takes any spaces or tabs between them.
bool isOriginSection(std::string_view header) {
    constexpr std::string_view Section = "[remote";
    if (lower(header.substr(0, Section.size())) != Section)
        return false;
    const std::string_view rest = header.substr(Section.size());
    const std::size_t name = rest.find_first_not_of(" \t");
    return name != 0 && name != std::string_view::npos && startsWith(rest.substr(name), "\"origin\"]");
}
}  // namespace

std::string nameInUrl(std::string_view url) {
    std::string_view text = trimmed(url);
    while (endsWith(text, "/"))
        text.remove_suffix(1);
    if (endsWith(text, ".git"))
        text.remove_suffix(4);
    const std::size_t cut = text.find_last_of("/:");
    return std::string(cut == std::string_view::npos ? text : text.substr(cut + 1));
}

std::string originName(const std::string &checkout) {
    std::istringstream config(readFile(configFolder(checkout) + "/config"));
    std::string line;
    std::string name;
    bool origin = false;
    while (std::getline(config, line)) {
        const std::string_view text = trimmed(line);
        if (startsWith(text, "[")) {
            origin = isOriginSection(text);
            continue;
        }
        const std::size_t equals = text.find('=');
        // As git does, the last of several URLs wins.
        if (origin && equals != std::string_view::npos && lower(trimmed(text.substr(0, equals))) == "url")
            name = nameInUrl(configValue(trimmed(text.substr(equals + 1))));
    }
    return name;
}
}
