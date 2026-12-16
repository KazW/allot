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
    std::istringstream config(readFile(checkout + "/.git/config"));
    std::string line;
    std::string name;
    bool origin = false;
    while (std::getline(config, line)) {
        const std::string_view text = trimmed(line);
        if (startsWith(text, "[")) {
            origin = text == "[remote \"origin\"]";
            continue;
        }
        const std::size_t equals = text.find('=');
        // As git does, the last of several URLs wins.
        if (origin && equals != std::string_view::npos && lower(trimmed(text.substr(0, equals))) == "url")
            name = nameInUrl(text.substr(equals + 1));
    }
    return name;
}
}
