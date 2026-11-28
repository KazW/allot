#pragma once

#include <QString>

// The result of an operation that can fail and has nothing else to return.
struct Outcome {
    QString error;  // empty on success
    [[nodiscard]] bool ok() const { return error.isEmpty(); }
    static Outcome failure(const QString &message) { return {message}; }
};
