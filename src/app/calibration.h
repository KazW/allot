#pragma once

#include "infra/claude/readings.h"

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QVector>

// A response reduced to what the calibration needs.
struct Sample {
    qint64 ts = 0;
    QString family;
    double units = 0;  // Tokens::units()
};

// How many percentage points of a window one cost unit of each model family
// uses, fitted from the plan's official readings against the transcripts.
struct Fit {
    QString window;
    QHash<QString, double> perUnit;  // percentage points per cost unit
    int intervals = 0;               // steps the fit used
    int outliers = 0;                // steps dropped as usage from elsewhere
    double rmse = 0;                 // percentage points per step
    bool calibrated = false;         // false: perUnit holds prior price ratios

    [[nodiscard]] double percentFor(const QString &family, double units) const;
    [[nodiscard]] QJsonObject toJson() const;
    static Fit fromJson(const QJsonObject &o);
};

namespace Calibration {
// The fewest steps a fit needs before it replaces the price-ratio prior.
constexpr int MinimumIntervals = 6;

// Walks the readings of the latest window, cuts them into steps where the
// official percentage rose by at least minStep (from 0% at the reset), sums
// the local cost of every step weighted by API price, and fits the one
// scale that turns cost into percentage points. Only the latest window
// counts: Anthropic changes the allotment from week to week, so other
// weeks' rates say nothing about this one. A step that rose far more
// than local usage explains was mostly someone else (claude.ai, another
// machine), so it's dropped and the fit runs again.
Fit fit(const QString &window, const QVector<Reading> &readings, const QVector<Sample> &samples, double minStep);
// Non-negative least squares for A x = y, small and dense; exposed for tests.
QVector<double> nnls(const QVector<QVector<double>> &a, const QVector<double> &y);

// A rise of the official percentage: from the moment one level was first
// reached to the moment a higher one was. Readings at or below the level
// already reached are ignored, because a session's status line repeats the
// header of its own last response, which can be older than another's.
struct Step {
    qint64 from = 0, to = 0;
    double delta = 0;
    qint64 resetsAt = 0;
};
QVector<Step> steps(QVector<Reading> readings, double minStep);

// Leave-one-out within one window: each step predicted by a fit of the
// window's other steps. Anthropic changes a plan's allotment from week to
// week but not within one, so a window's steps should agree with each
// other; how far off this is, is how far off the per-project shares are.
struct Check {
    Step step;
    double predicted = -1;
    int trainedOn = 0;
};
QVector<Check> crossValidate(const QVector<Reading> &readings, const QVector<Sample> &samples, double minStep,
                             double minimum);
}
