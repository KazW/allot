#include "infra/plain/files.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <string_view>
#include <system_error>

namespace fs = std::filesystem;

namespace Plain {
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

bool isFile(const std::string &path) {
    std::error_code error;
    return fs::is_regular_file(path, error);
}

bool isDirectory(const std::string &path) {
    std::error_code error;
    return fs::is_directory(path, error);
}

std::int64_t fileSize(const std::string &path) {
    std::error_code error;
    const std::uintmax_t size = fs::file_size(path, error);
    return error ? 0 : static_cast<std::int64_t>(size);
}

std::string readFile(const std::string &path) {
    constexpr std::int64_t Most = std::int64_t{64} * 1024 * 1024;
    const std::int64_t size = fileSize(path);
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
    for (fs::directory_iterator it(directory, error); !error && it != fs::directory_iterator(); it.increment(error)) {
        const std::string name = it->path().filename().string();
        if (name.empty() || name.front() == '.')
            continue;
        std::error_code ignored;
        if (it->is_regular_file(ignored))
            found.files.push_back(it->path().string());
        else if (it->is_directory(ignored))
            (it->is_symlink(ignored) ? found.links : found.directories).push_back(it->path().string());
    }
    found.complete = !error || error == std::errc::no_such_file_or_directory;
    return found;
}
}
