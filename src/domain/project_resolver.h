#pragma once

#include <QString>

// Which project a working directory is charged to.
class ProjectResolver {
  public:
    virtual ~ProjectResolver() = default;
    // The project path for a directory: a checkout the agent made for a
    // session belongs to the project it came from.
    [[nodiscard]] virtual QString canonical(const QString &directory) const = 0;
};
