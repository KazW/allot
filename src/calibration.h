#pragma once

#include "readings.h"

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

    double percentFor(const QString &family, double units) const;
    QJsonObject toJson() const;
    static Fit fromJson(const QJsonObject &o);
};

namespace Calibration {
// The fewest steps a fit needs before it replaces the price-ratio prior.
constexpr int MinimumIntervals = 6;

// Walks the readings, cuts them into steps where the official percentage
// rose by at least minStep within one window, sums each family's local cost
// in every step, and solves step = sum(perUnit[f] * units[f]) by
// non-negative least squares. A step that rose far more than local usage
// explains was mostly someone else (claude.ai, another machine), so it's
// dropped and the fit runs again.
Fit fit(const QString &window, const QVector<Reading> &readings, const QVector<Sample> &samples, double minStep);
// Non-negative least squares for A x = y, small and dense; exposed for tests.
QVector<double> nnls(const QVector<QVector<double>> &a, const QVector<double> &y);
}
