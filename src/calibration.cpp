#include "calibration.h"

#include "usage.h"

#include <QJsonArray>
#include <QSet>
#include <algorithm>
#include <cmath>

double Fit::percentFor(const QString &family, double units) const {
    if (perUnit.contains(family))
        return perUnit.value(family) * units;
    // A family the fit hasn't seen is scaled from the ones it has by API price.
    double ratio = 0, weight = 0;
    for (auto it = perUnit.begin(); it != perUnit.end(); ++it) {
        ratio += it.value() / priorPrice(it.key());
        weight += 1;
    }
    return (weight > 0 ? ratio / weight : 0) * priorPrice(family) * units;
}

QJsonObject Fit::toJson() const {
    QJsonObject per;
    for (auto it = perUnit.begin(); it != perUnit.end(); ++it)
        per.insert(it.key(), it.value());
    return {{"window", window}, {"perUnit", per}, {"intervals", intervals}, {"outliers", outliers},
            {"rmse", rmse}, {"calibrated", calibrated}};
}

Fit Fit::fromJson(const QJsonObject &o) {
    Fit f;
    f.window = o.value("window").toString();
    const QJsonObject per = o.value("perUnit").toObject();
    for (auto it = per.begin(); it != per.end(); ++it)
        f.perUnit.insert(it.key(), it.value().toDouble());
    f.intervals = o.value("intervals").toInt();
    f.outliers = o.value("outliers").toInt();
    f.rmse = o.value("rmse").toDouble();
    f.calibrated = o.value("calibrated").toBool();
    return f;
}

namespace Calibration {
QVector<double> nnls(const QVector<QVector<double>> &a, const QVector<double> &y) {
    const int n = a.isEmpty() ? 0 : a.first().size();
    // Normal equations, then cyclic coordinate descent clamped at zero: with
    // a handful of model families this converges quickly and needs no
    // linear-algebra library.
    QVector<QVector<double>> ata(n, QVector<double>(n, 0));
    QVector<double> aty(n, 0), x(n, 0);
    for (int r = 0; r < a.size(); ++r)
        for (int i = 0; i < n; ++i) {
            aty[i] += a[r][i] * y[r];
            for (int j = 0; j < n; ++j)
                ata[i][j] += a[r][i] * a[r][j];
        }
    for (int iteration = 0; iteration < 2000; ++iteration) {
        double change = 0;
        for (int i = 0; i < n; ++i) {
            if (ata[i][i] <= 0)
                continue;
            double s = aty[i];
            for (int j = 0; j < n; ++j)
                if (j != i)
                    s -= ata[i][j] * x[j];
            const double next = std::max(0.0, s / ata[i][i]);
            change = std::max(change, std::abs(next - x[i]));
            x[i] = next;
        }
        if (change < 1e-12)
            break;
    }
    return x;
}

namespace {
struct Step { qint64 from, to; double delta; };

QVector<Step> steps(QVector<Reading> readings, double minStep) {
    std::sort(readings.begin(), readings.end(), [](const Reading &a, const Reading &b) { return a.ts < b.ts; });
    QVector<Step> out;
    int anchor = -1;
    for (int i = 0; i < readings.size(); ++i) {
        const Reading &r = readings[i];
        if (anchor < 0) {
            anchor = i;
            continue;
        }
        const Reading &a = readings[anchor];
        // A new reset time is a new window; a long silence can't be pinned
        // to the transcripts closely enough to fit.
        const bool sameWindow = std::llabs(r.resetsAt - a.resetsAt) < 10 * 60 * 1000;
        const double delta = r.percent - a.percent;
        if (!sameWindow || r.ts - a.ts > 6LL * 3600 * 1000 || delta < 0) {
            anchor = i;
            continue;
        }
        if (delta >= minStep) {
            out.append({a.ts, r.ts, delta});
            anchor = i;
        }
    }
    return out;
}
}

Fit fit(const QString &window, const QVector<Reading> &readings, const QVector<Sample> &samples, double minStep) {
    Fit result;
    result.window = window;

    // Families in a stable order, and running totals of each family's cost
    // so a step's usage is two lookups.
    QStringList families;
    for (const auto &s : samples)
        if (!families.contains(s.family))
            families.append(s.family);
    families.sort();
    QVector<qint64> times;
    QVector<QVector<double>> cumulative(families.size());
    QVector<double> running(families.size(), 0);
    times.reserve(samples.size());
    for (const auto &s : samples) {
        running[families.indexOf(s.family)] += s.units;
        times.append(s.ts);
        for (int f = 0; f < families.size(); ++f)
            cumulative[f].append(running[f]);
    }
    auto usageAt = [&](qint64 t, int f) {
        const auto it = std::upper_bound(times.begin(), times.end(), t);
        const int index = int(it - times.begin()) - 1;
        return index < 0 ? 0.0 : cumulative[f][index];
    };

    // Rows in millions of units, so the solver works with sane magnitudes.
    QVector<QVector<double>> rows;
    QVector<double> deltas;
    for (const auto &step : steps(readings, minStep)) {
        QVector<double> row(families.size(), 0);
        double local = 0;
        for (int f = 0; f < families.size(); ++f) {
            row[f] = (usageAt(step.to, f) - usageAt(step.from, f)) / 1e6;
            local += row[f];
        }
        if (local <= 0)
            continue;  // Nothing local to attribute; it was all elsewhere.
        rows.append(row);
        deltas.append(step.delta);
    }

    auto solve = [&](const QVector<QVector<double>> &a, const QVector<double> &y, double *rmse) {
        const QVector<double> x = nnls(a, y);
        double sum = 0;
        for (int r = 0; r < a.size(); ++r) {
            double predicted = 0;
            for (int f = 0; f < x.size(); ++f)
                predicted += a[r][f] * x[f];
            sum += (y[r] - predicted) * (y[r] - predicted);
        }
        *rmse = a.isEmpty() ? 0 : std::sqrt(sum / a.size());
        return x;
    };

    double rmse = 0;
    QVector<double> x = solve(rows, deltas, &rmse);
    // One pass of outlier removal: steps far above what local usage predicts.
    QVector<QVector<double>> keptRows;
    QVector<double> keptDeltas;
    for (int r = 0; r < rows.size(); ++r) {
        double predicted = 0;
        for (int f = 0; f < x.size(); ++f)
            predicted += rows[r][f] * x[f];
        if (deltas[r] - predicted > std::max(0.5, 2.5 * rmse)) {
            ++result.outliers;
            continue;
        }
        keptRows.append(rows[r]);
        keptDeltas.append(deltas[r]);
    }
    if (result.outliers > 0)
        x = solve(keptRows, keptDeltas, &rmse);

    result.intervals = keptRows.size();
    result.rmse = rmse;
    QSet<QString> fitted;
    for (int f = 0; f < families.size(); ++f) {
        double seen = 0;
        for (const auto &row : keptRows)
            seen += row[f];
        if (seen > 0 && x[f] > 0) {
            result.perUnit.insert(families[f], x[f] / 1e6);
            fitted.insert(families[f]);
        }
    }
    result.calibrated = result.intervals >= MinimumIntervals && !fitted.isEmpty();
    if (!result.calibrated) {
        // The prior: relative API prices. Only the ratios matter until the
        // fit takes over; the report scales them to the official percentage.
        result.perUnit.clear();
        for (const auto &family : families)
            result.perUnit.insert(family, priorPrice(family));
    }
    return result;
}
}
