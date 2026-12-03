#pragma once
// clang-format off
struct [[nodiscard]] Outcome {
    [[nodiscard]] bool ok() const { return true; }
};
[[nodiscard]] bool fine();
Outcome alsoFine();
void nothingToUse();
int count();
