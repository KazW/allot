#include "app/calibration.h"

#include "infra/claude/readings.h"
#include "domain/usage.h"

#include <QJsonArray>
#include <QSet>
#include <algorithm>
#include <cmath>

double Fit::percentFor(const QString &family, double units) const {
    if (perUnit.contains(family))
        return perUnit.value(family) * units;
    // A family the fit hasn't seen is scaled from the ones it has by API price.
    double ratio = 0;
    double weight = 0;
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
    return {{"window", window},     {"perUnit", per}, {"intervals", intervals},
            {"outliers", outliers}, {"rmse", rmse},   {"calibrated", calibrated}};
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
    const qsizetype n = a.isEmpty() ? 0 : a.first().size();
    // Normal equations, then cyclic coordinate descent clamped at zero: with
    // a handful of model families this converges quickly and needs no
    // linear-algebra library.
    QVector<QVector<double>> ata(n, QVector<double>(n, 0));
    QVector<double> aty(n, 0);
    QVector<double> x(n, 0);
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

QVector<Step> steps(QVector<Reading> readings, double minStep) {
    std::sort(readings.begin(), readings.end(), [](const Reading &a, const Reading &b) { return a.ts < b.ts; });
    QVector<Step> out;
    qint64 resetsAt = 0;
    qint64 anchorAt = 0;
    double anchor = -1;
    double level = -1;
    for (const Reading &r : readings) {
        // Sources disagree about a reset by up to an hour (a time zone
        // rendered in a message), so readings within two hours of the same
        // reset describe the same window.
        if (anchor < 0 || std::llabs(r.resetsAt - resetsAt) > 2LL * 3600 * 1000) {
            if (anchor >= 0 && r.resetsAt < resetsAt)
                continue;  // A late reading of a window already over.
            // A window starts at 0% when it resets, so its first reading is
            // already a step from there.
            resetsAt = r.resetsAt;
            const qint64 start = r.resetsAt - Readings::windowLength(r.window);
            anchor = level = 0;
            anchorAt = start;
            if (r.ts < start || r.resetsAt <= 0) {
                anchor = level = r.percent;
                anchorAt = r.ts;
                continue;
            }
        }
        if (r.percent <= level)
            continue;
        level = r.percent;
        if (level - anchor >= minStep) {
            out.append({anchorAt, r.ts, level - anchor, resetsAt});
            anchor = level;
            anchorAt = r.ts;
        }
    }
    return out;
}

namespace {
// Each family's cost between two times, from running totals.
struct Usage {
    QStringList families;
    QVector<qint64> times;
    QVector<QVector<double>> cumulative;

    explicit Usage(const QVector<Sample> &samples) {
        for (const auto &s : samples)
            if (!families.contains(s.family))
                families.append(s.family);
        families.sort();
        cumulative.resize(families.size());
        QVector<double> running(families.size(), 0);
        times.reserve(samples.size());
        for (const auto &s : samples) {
            running[families.indexOf(s.family)] += s.units;
            times.append(s.ts);
            for (int f = 0; f < families.size(); ++f)
                cumulative[f].append(running[f]);
        }
    }
    [[nodiscard]] double at(qint64 t, int f) const {
        const auto it = std::upper_bound(times.begin(), times.end(), t);
        const int index = static_cast<int>(it - times.begin()) - 1;
        return index < 0 ? 0.0 : cumulative[f][index];
    }
    // One column: every family's cost weighted by its API price, in millions
    // of units. The plan's accounting is fitted as one scale on top of the
    // price ratios: a few weeks of limit hits can't pin down a weight per
    // model (they disagree by more than the models differ), but they do
    // pin down the scale, and what it can't explain is usage elsewhere.
    [[nodiscard]] QVector<double> row(const Step &s) const {
        double weighted = 0;
        for (int f = 0; f < families.size(); ++f)
            weighted += priorPrice(families[f]) * (at(s.to, f) - at(s.from, f));
        return {weighted / 1e6};
    }
};

double dot(const QVector<double> &a, const QVector<double> &b) {
    double sum = 0;
    for (int i = 0; i < a.size(); ++i)
        sum += a[i] * b[i];
    return sum;
}

// Fits rows to deltas with one pass of outlier removal: a step that rose far
// more than local usage explains was mostly someone else (claude.ai, another
// machine), so it's dropped and the fit runs again.
QVector<double> robustFit(const QVector<QVector<double>> &rows, const QVector<double> &deltas, int *kept, int *outliers,
                          double *rmse) {
    const auto solve = [](const QVector<QVector<double>> &a, const QVector<double> &y, double *error) {
        const QVector<double> x = nnls(a, y);
        double sum = 0;
        for (int r = 0; r < a.size(); ++r)
            sum += (y[r] - dot(a[r], x)) * (y[r] - dot(a[r], x));
        *error = a.isEmpty() ? 0 : std::sqrt(sum / static_cast<double>(a.size()));
        return x;
    };
    QVector<double> x = solve(rows, deltas, rmse);
    QVector<QVector<double>> keptRows;
    QVector<double> keptDeltas;
    *outliers = 0;
    for (int r = 0; r < rows.size(); ++r) {
        if (deltas[r] - dot(rows[r], x) > std::max(0.5, 2.5 * *rmse)) {
            ++*outliers;
            continue;
        }
        keptRows.append(rows[r]);
        keptDeltas.append(deltas[r]);
    }
    if (*outliers > 0)
        x = solve(keptRows, keptDeltas, rmse);
    *kept = static_cast<int>(keptRows.size());
    return x;
}
}

QVector<Check> crossValidate(const QVector<Reading> &readings, const QVector<Sample> &samples, double minStep,
                             double minimum) {
    const Usage usage(samples);
    const QVector<Step> all = steps(readings, minStep);
    QVector<Check> checks;
    for (int held = 0; held < all.size(); ++held) {
        if (all[held].delta < minimum)
            continue;
        QVector<QVector<double>> rows;
        QVector<double> deltas;
        for (int i = 0; i < all.size(); ++i) {
            // Only the same window, and never a step overlapping the held-out
            // span, or the check would peek at its own usage.
            if (i == held || std::llabs(all[i].resetsAt - all[held].resetsAt) > 2LL * 3600 * 1000
                || (all[i].from < all[held].to && all[i].to > all[held].from))
                continue;
            const QVector<double> row = usage.row(all[i]);
            double local = 0;
            for (const double v : row)
                local += v;
            if (local > 0) {
                rows.append(row);
                deltas.append(all[i].delta);
            }
        }
        Check check{all[held], -1, 0};
        if (!rows.isEmpty()) {
            int kept = 0;
            int outliers = 0;
            double rmse = 0;
            const QVector<double> x = robustFit(rows, deltas, &kept, &outliers, &rmse);
            check.predicted = dot(usage.row(all[held]), x);
            check.trainedOn = kept;
        }
        checks.append(check);
    }
    return checks;
}

Fit fit(const QString &window, const QVector<Reading> &readings, const QVector<Sample> &samples, double minStep) {
    Fit result;
    result.window = window;
    const Usage usage(samples);

    // Only the latest window's steps: the allotment changes between weeks.
    QVector<Step> all;
    qint64 latestReset = 0;
    for (const Step &step : steps(readings, minStep))
        latestReset = std::max(latestReset, step.resetsAt);
    for (const Step &step : steps(readings, minStep))
        if (std::llabs(step.resetsAt - latestReset) <= 2LL * 3600 * 1000)
            all.append(step);

    QVector<QVector<double>> rows;
    QVector<double> deltas;
    for (const auto &step : all) {
        const QVector<double> row = usage.row(step);
        double local = 0;
        for (const double v : row)
            local += v;
        if (local <= 0)
            continue;  // Nothing local to attribute; it was all elsewhere.
        rows.append(row);
        deltas.append(step.delta);
    }

    int kept = 0;
    const QVector<double> x = robustFit(rows, deltas, &kept, &result.outliers, &result.rmse);
    result.intervals = kept;
    const double scale = x.value(0) / 1e6;
    for (const auto &family : usage.families)
        result.perUnit.insert(family, scale * priorPrice(family));
    // One step already fixes the scale (the week so far: 0% at the reset to
    // the latest reading); "calibrated" means enough steps to also confirm
    // the rate held and to tell usage elsewhere apart.
    result.calibrated = result.intervals >= MinimumIntervals && scale > 0;
    if (!result.calibrated) {
        // The prior: relative API prices. Only the ratios matter until the
        // fit takes over; the report scales them to the official percentage.
        result.perUnit.clear();
        for (const auto &family : usage.families)
            result.perUnit.insert(family, priorPrice(family));
    }
    return result;
}
}
