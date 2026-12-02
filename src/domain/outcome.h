#pragma once

#include <string>

// The result of an operation that can fail and has nothing else to return.
struct [[nodiscard]] Outcome {
    std::string error;  // empty on success
    [[nodiscard]] bool ok() const { return error.empty(); }
    static Outcome failure(const std::string &message) { return {message}; }
};
