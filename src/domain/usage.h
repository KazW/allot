#pragma once

#include <QString>
#include <cstdint>

// Token counts for one response, or summed over many.
struct Tokens {
    std::int64_t input = 0;
    std::int64_t output = 0;
    std::int64_t cacheWrite5m = 0;
    std::int64_t cacheWrite1h = 0;
    std::int64_t cacheRead = 0;

    Tokens &operator+=(const Tokens &other);
    [[nodiscard]] std::int64_t total() const { return input + output + cacheWrite5m + cacheWrite1h + cacheRead; }
    // Cost-weighted size in "input-token equivalents", using the ratios API
    // prices commonly share across models: output 5x, cache writes 1.25x
    // (5 minute) and 2x (1 hour), cache reads 0.1x. Plan limits aren't
    // published, so this is only the shape; the per-family scale comes from
    // the calibration.
    [[nodiscard]] double units() const;
};

// One API response as recorded in a transcript.
struct Message {
    QString id;
    std::int64_t ts = 0;  // ms since epoch
    QString project;
    QString session;
    QString model;
    QString family;
    Tokens tokens;
};
