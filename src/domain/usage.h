#pragma once

#include <QString>
#include <QtGlobal>

// Token counts for one response, or summed over many.
struct Tokens {
    qint64 input = 0;
    qint64 output = 0;
    qint64 cacheWrite5m = 0;
    qint64 cacheWrite1h = 0;
    qint64 cacheRead = 0;

    Tokens &operator+=(const Tokens &other);
    [[nodiscard]] qint64 total() const { return input + output + cacheWrite5m + cacheWrite1h + cacheRead; }
    // Cost-weighted size in "input-token equivalents", using the ratios
    // Anthropic's API prices share across models: output 5x, cache writes
    // 1.25x (5 minute) and 2x (1 hour), cache reads 0.1x. Plan limits aren't
    // published, so this is only the shape; the per-family scale comes from
    // the calibration.
    [[nodiscard]] double units() const;
};

// One API response as recorded in a transcript.
struct Message {
    QString id;
    qint64 ts = 0;  // ms since epoch
    QString project;
    QString session;
    QString model;
    QString family;
    Tokens tokens;
};

// The model family a response is priced as: opus, sonnet, haiku, fable, or
// other, with "-fast" appended for fast mode, which costs more per token.
QString modelFamily(const QString &model, const QString &speed = {});
// API price of a family relative to haiku, the calibration's starting point
// before it has seen enough readings to fit its own.
double priorPrice(const QString &family);
