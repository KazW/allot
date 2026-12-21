#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Paths and directory listings on the standard library alone. Nothing here
// throws for a file that is missing or can't be read.
namespace Plain {
// The path without "//", ".", "..", and a "/" at the end, worked out from the
// text alone.
std::string cleanPath(std::string_view path);
// The path from the root, cleaned.
std::string absolutePath(const std::string &path);
// The first folder of a path below root; empty when the path isn't below it.
std::string firstFolder(const std::string &root, const std::string &path);

// Decode a dash-separated absolute path, preferring the longest existing
// directory name at each level. Unresolved dashes become separators.
std::string decodeDashedPath(const std::string &folder);

bool isFile(const std::string &path);
// 0 when there is no such file; nothing when it is there but can't be looked at.
std::optional<std::int64_t> fileSize(const std::string &path);

// A small file's contents; empty when it can't be read or is larger than 64 MiB.
std::string readFile(const std::string &path);

bool isDirectory(const std::string &path);

// What a directory holds, without hidden entries. Links to directories are
// kept apart, so that walking a tree can't go round in circles.
struct Listing {
    std::vector<std::string> files;
    std::vector<std::string> directories;
    std::vector<std::string> links;
    bool complete = true;  // false when it is there but couldn't all be read, or holds over a million entries
};
Listing list(const std::string &directory);
}
