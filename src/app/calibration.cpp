#include "app/calibration.h"

#include "domain/window.h"
#include "domain/usage.h"

#include "domain/contract.h"

#include <string>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <numeric>

namespace Calibration {
std::vector<double> nnls(const std::vector<std::vector<double>> &a, const std::vector<double> &y) {
    const std::size_t n = a.empty() ? 0 : a.front().size();
    // Normal equations, then cyclic coordinate descent clamped at zero: with
    // a handful of model families this converges quickly and needs no
    // linear-algebra library.
    std::vector<std::vector<double>> ata(n, std::vector<double>(n, 0));
    std::vector<double> aty(n, 0);
    std::vector<double> x(n, 0);
    for (std::size_t r = 0; r < a.size(); ++r)
        for (std::size_t i = 0; i < n; ++i) {
            aty[i] += a[r][i] * y[r];
            for (std::size_t j = 0; j < n; ++j)
                ata[i][j] += a[r][i] * a[r][j];
        }
    for (int iteration = 0; iteration < 2000; ++iteration) {
        double change = 0;
        for (std::size_t i = 0; i < n; ++i) {
            if (ata[i][i] <= 0)
                continue;
            double s = aty[i];
            for (std::size_t j = 0; j < n; ++j)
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

std::vector<Step> steps(std::vector<Reading> readings, double minStep, std::int64_t windowLength) {
    // Readings come from outside (plan, transcripts, stored rows): one with a
    // number that can't be real is skipped, not trusted.
    readings.erase(std::remove_if(readings.begin(), readings.end(), [](const Reading &r) { return !r.plausible(); }),
                   readings.end());
    std::sort(readings.begin(), readings.end(), [](const Reading &a, const Reading &b) { return a.ts < b.ts; });
    // A window has a length: a zero one would put every start at its reset.
    // Provider declarations are program constants (a test pins them), not input.
    ALLOT_EXPECT(windowLength > 0);
    std::vector<Step> out;
    std::int64_t resetsAt = 0;
    std::int64_t anchorAt = 0;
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
            const std::int64_t start = r.resetsAt - windowLength;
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
            // A step climbs (a reading is a new high, and percents are finite) and
            // ends no earlier than it began (the readings are sorted by time, and
            // a start is never later than the reading that opens the window).
            ALLOT_EXPECT(level > anchor && r.ts >= anchorAt);
            out.push_back({anchorAt, r.ts, level - anchor, resetsAt});
            anchor = level;
            anchorAt = r.ts;
        }
    }
    return out;
}

namespace {
// Each family's cost between two times, from running totals.
struct Usage {
    std::vector<std::string> families;  // sorted, each once
    std::vector<std::int64_t> times;
    std::vector<std::vector<double>> cumulative;  // by family, then by sample
    const Prices &m_prices;

    Usage(const std::vector<Sample> &samples, const Prices &prices) : m_prices(prices) {
        for (const auto &s : samples)
            if (std::find(families.begin(), families.end(), s.family) == families.end())
                families.push_back(s.family);
        std::sort(families.begin(), families.end());
        cumulative.resize(families.size());
        for (auto &column : cumulative)
            column.reserve(samples.size());
        std::vector<double> running(families.size(), 0);
        times.reserve(samples.size());
        for (const auto &s : samples) {
            const auto family =
                static_cast<std::size_t>(std::find(families.begin(), families.end(), s.family) - families.begin());
            running[family] += s.units;
            times.push_back(s.ts);
            for (std::size_t f = 0; f < families.size(); ++f)
                cumulative[f].push_back(running[f]);
        }
    }
    [[nodiscard]] double at(std::int64_t t, std::size_t f) const {
        const auto after = static_cast<std::size_t>(std::upper_bound(times.begin(), times.end(), t) - times.begin());
        return after == 0 ? 0.0 : cumulative[f][after - 1];
    }
    // One column: every family's cost weighted by its API price, in millions
    // of units. The plan's accounting is fitted as one scale on top of the
    // price ratios: a few weeks of limit hits can't pin down a weight per
    // model (they disagree by more than the models differ), but they do
    // pin down the scale, and what it can't explain is usage elsewhere.
    [[nodiscard]] std::vector<double> row(const Step &s) const {
        double weighted = 0;
        for (std::size_t f = 0; f < families.size(); ++f)
            weighted += m_prices.of(families[f]) * (at(s.to, f) - at(s.from, f));
        return {weighted / 1e6};
    }
};

double dot(const std::vector<double> &a, const std::vector<double> &b) {
    double sum = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        sum += a[i] * b[i];
    return sum;
}

// Fits rows to deltas with one pass of outlier removal: a step that rose far
// more than local usage explains was mostly someone else (another app, another
// machine), so it's dropped and the fit runs again.
std::vector<double> robustFit(const std::vector<std::vector<double>> &rows, const std::vector<double> &deltas,
                              int *kept, int *outliers, double *rmse) {
    const auto solve = [](const std::vector<std::vector<double>> &a, const std::vector<double> &y, double *error) {
        const std::vector<double> x = nnls(a, y);
        double sum = 0;
        for (std::size_t r = 0; r < a.size(); ++r)
            sum += (y[r] - dot(a[r], x)) * (y[r] - dot(a[r], x));
        *error = a.empty() ? 0 : std::sqrt(sum / static_cast<double>(a.size()));
        return x;
    };
    std::vector<double> x = solve(rows, deltas, rmse);
    std::vector<std::vector<double>> keptRows;
    std::vector<double> keptDeltas;
    *outliers = 0;
    for (std::size_t r = 0; r < rows.size(); ++r) {
        if (deltas[r] - dot(rows[r], x) > std::max(0.5, 2.5 * *rmse)) {
            ++*outliers;
            continue;
        }
        keptRows.push_back(rows[r]);
        keptDeltas.push_back(deltas[r]);
    }
    if (*outliers > 0)
        x = solve(keptRows, keptDeltas, rmse);
    *kept = static_cast<int>(keptRows.size());
    return x;
}
}

std::vector<Check> crossValidate(const WindowSpec &window, const Prices &prices, const std::vector<Reading> &readings,
                                 const std::vector<Sample> &samples, StepLimits limits) {
    const Usage usage(samples, prices);
    const std::vector<Step> all = steps(readings, limits.minStep, window.length);
    std::vector<Check> checks;
    for (std::size_t held = 0; held < all.size(); ++held) {
        if (all[held].delta < limits.minimum)
            continue;
        std::vector<std::vector<double>> rows;
        std::vector<double> deltas;
        for (std::size_t i = 0; i < all.size(); ++i) {
            // Only the same window, and never a step overlapping the held-out
            // span, or the check would peek at its own usage.
            if (i == held || std::llabs(all[i].resetsAt - all[held].resetsAt) > 2LL * 3600 * 1000
                || (all[i].from < all[held].to && all[i].to > all[held].from))
                continue;
            const std::vector<double> row = usage.row(all[i]);
            const double local = std::accumulate(row.cbegin(), row.cend(), 0.0);
            if (local > 0) {
                rows.push_back(row);
                deltas.push_back(all[i].delta);
            }
        }
        Check check{all[held], -1, 0};
        if (!rows.empty()) {
            int kept = 0;
            int outliers = 0;
            double rmse = 0;
            const std::vector<double> x = robustFit(rows, deltas, &kept, &outliers, &rmse);
            check.predicted = dot(usage.row(all[held]), x);
            check.trainedOn = kept;
        }
        checks.push_back(check);
    }
    return checks;
}

Fit fit(const WindowSpec &window, const Prices &prices, const std::vector<Reading> &readings,
        const std::vector<Sample> &samples, double minStep) {
    Fit result;
    result.window = window.id;
    const Usage usage(samples, prices);

    // Only the latest window's steps: the allotment changes between weeks.
    std::vector<Step> all;
    const auto windowSteps = steps(readings, minStep, window.length);
    const std::int64_t latestReset =
        std::accumulate(windowSteps.cbegin(), windowSteps.cend(), std::int64_t{0},
                        [](std::int64_t latest, const Step &step) { return std::max(latest, step.resetsAt); });
    std::copy_if(windowSteps.cbegin(), windowSteps.cend(), std::back_inserter(all), [latestReset](const Step &step) {
        return std::llabs(step.resetsAt - latestReset) <= 2LL * 3600 * 1000;
    });

    std::vector<std::vector<double>> rows;
    std::vector<double> deltas;
    for (const auto &step : all) {
        const std::vector<double> row = usage.row(step);
        const double local = std::accumulate(row.cbegin(), row.cend(), 0.0);
        if (local <= 0)
            continue;  // Nothing local to attribute; it was all elsewhere.
        rows.push_back(row);
        deltas.push_back(step.delta);
    }

    int kept = 0;
    const std::vector<double> x = robustFit(rows, deltas, &kept, &result.outliers, &result.rmse);
    result.intervals = kept;
    const double scale = (x.empty() ? 0.0 : x.front()) / 1e6;
    for (const auto &family : usage.families)
        result.perUnit.insert_or_assign(family, scale * prices.of(family));
    // One step already fixes the scale (the week so far: 0% at the reset to
    // the latest reading); "calibrated" means enough steps to also confirm
    // the rate held and to tell usage elsewhere apart.
    result.calibrated = result.intervals >= MinimumIntervals && scale > 0;
    if (!result.calibrated) {
        // The prior: relative API prices. Only the ratios matter until the
        // fit takes over; the report scales them to the official percentage.
        result.perUnit.clear();
        for (const auto &family : usage.families)
            result.perUnit.insert_or_assign(family, prices.of(family));
    }
    return result;
}
}
