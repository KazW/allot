#pragma once

#include <string>
#include <string_view>

namespace Plain {
// The repository's name in a remote's URL: "app" for "git@host:me/app.git".
std::string nameInUrl(std::string_view url);
// The name in the URL of the "origin" remote of the checkout at a folder, read
// from its git configuration (a linked worktree's is the repository's); empty when it has none.
std::string originName(const std::string &checkout);
}
