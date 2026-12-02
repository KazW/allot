#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <cstdint>
#include "domain/window.h"

// A response reduced to what the calibration needs.
struct Sample {
    std::int64_t ts = 0;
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

    [[nodiscard]] double percentFor(const QString &family, double units, const Prices &prices) const;
    [[nodiscard]] QJsonObject toJson() const;
    static Fit fromJson(const QJsonObject &o);
};
