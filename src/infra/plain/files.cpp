#include "infra/plain/files.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace fs = std::filesystem;

namespace Plain {
namespace {
constexpr std::size_t MostEntries = 1000000;

// Nothing is there, as opposed to something that can't be looked at.
bool absent(std::error_code error) {
    return error == std::errc::no_such_file_or_directory || error == std::errc::not_a_directory
           || error == std::errc::too_many_symbolic_link_levels;
}

// Puts an entry where it belongs; false when it can't be told what it is.
bool sortEntry(const fs::directory_entry &entry, Listing &found) {
    std::error_code error;
    if (entry.is_regular_file(error)) {
        found.files.push_back(entry.path().string());
        return true;
    }
    if (entry.is_directory(error)) {
        std::error_code ignored;  // it was looked at just now
        (entry.is_symlink(ignored) ? found.links : found.directories).push_back(entry.path().string());
        return true;
    }
    return !error || absent(error);
}
}  // namespace

std::string cleanPath(std::string_view path) {
    std::string clean = fs::path(path).lexically_normal().string();
    if (clean.size() > 1 && clean.back() == '/')
        clean.pop_back();
    return clean;
}

std::string absolutePath(const std::string &path) {
    std::error_code error;
    const fs::path absolute = fs::absolute(path, error);
    return cleanPath(error ? path : absolute.string());
}

std::string firstFolder(const std::string &root, const std::string &path) {
    const std::string prefix = root + "/";
    if (path.compare(0, prefix.size(), prefix) != 0)
        return {};
    return path.substr(prefix.size(), path.find('/', prefix.size()) - prefix.size());
}

std::string decodeDashedPath(const std::string &folder) {
    std::string path = folder;
    if (path.empty() || path.front() != '-')
        path.insert(0, 1, '-');
    path.front() = '/';
    // Each match consumes a directory. Try the remaining suffix first,
    // then shorten it one dash at a time before committing a separator.
    std::size_t start = 1;
    // loop bound: each match advances start past at least one dash.
    while (start < path.size()) {
        std::size_t end = path.size();
        // loop bound: each failed lookup moves end to an earlier dash or npos.
        while (end != std::string::npos && end > start && !isDirectory(path.substr(0, end)))
            end = path.rfind('-', end - 1);
        if (end == std::string::npos || end <= start)
            break;
        if (end == path.size())
            return path;
        path[end] = '/';
        start = end + 1;
    }
    std::replace(path.begin() + static_cast<std::ptrdiff_t>(start), path.end(), '-', '/');
    return path;
}

bool isFile(const std::string &path) {
    std::error_code error;
    return fs::is_regular_file(path, error);
}

bool isDirectory(const std::string &path) {
    std::error_code error;
    return fs::is_directory(path, error);
}

std::optional<std::int64_t> fileSize(const std::string &path) {
    std::error_code error;
    const std::uintmax_t size = fs::file_size(path, error);
    if (error)
        return absent(error) ? std::optional<std::int64_t>(0) : std::nullopt;
    return static_cast<std::int64_t>(size);
}

std::string readFile(const std::string &path) {
    constexpr std::int64_t Most = std::int64_t{64} * 1024 * 1024;
    const std::int64_t size = fileSize(path).value_or(0);
    std::ifstream file(path, std::ios::binary);
    if (size > Most || !file.is_open())
        return {};
    std::string text(static_cast<std::size_t>(size), '\0');
    file.read(text.data(), size);
    text.resize(static_cast<std::size_t>(file.gcount()));
    return text;
}

Listing list(const std::string &directory) {
    Listing found;
    std::error_code error;
    bool sorted = true;
    std::size_t entries = 0;
    fs::directory_iterator it(directory, error);
    for (; !error && it != fs::directory_iterator() && entries < MostEntries; it.increment(error)) {
        ++entries;
        const std::string name = it->path().filename().string();
        if (!name.empty() && name.front() != '.')
            sorted = sortEntry(*it, found) && sorted;
    }
    const bool all = error ? error == std::errc::no_such_file_or_directory : it == fs::directory_iterator();
    found.complete = sorted && all;
    return found;
}
}
