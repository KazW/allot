#pragma once

#include <string>

// Which project a working directory is charged to.
class ProjectResolver {
  public:
    virtual ~ProjectResolver() = default;
    // The project path for a directory: a checkout the agent made for a
    // session belongs to the project it came from.
    [[nodiscard]] virtual std::string canonical(const std::string &directory) const = 0;
};
