#pragma once

#include "domain/fit.h"
#include "domain/window.h"
#include "domain/reading.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace Calibration {
// The fewest steps a fit needs before it replaces the price-ratio prior.
constexpr int MinimumIntervals = 6;

// A rise of the official percentage: from the moment one level was first
// reached to the moment a higher one was. Readings at or below the level
// already reached are ignored, because a session's status line repeats the
// header of its own last response, which can be older than another's.
struct Step {
    std::int64_t from = 0, to = 0;
    double delta = 0;
    std::int64_t resetsAt = 0;
};
std::vector<Step> steps(std::vector<Reading> readings, double minStep, std::int64_t windowLength);

// What the responses cost between the moments that bound the steps the
// readings make, folded in one sample at a time so the responses themselves
// are never held: its size follows the number of steps and families, never
// the number of responses. Build it from the readings, `add` every sample in
// any order, `finish` it, then hand it to `fit` or `crossValidate`.
class Usage {
  public:
    // The steps `readings` make at `minStep` in windows of `windowLength`.
    Usage(const std::vector<Reading> &readings, double minStep, std::int64_t windowLength);
    void add(std::int64_t ts, const std::string &family, double units);
    // Turns the sums of the gaps between the moments into running totals.
    void finish();
    [[nodiscard]] const std::vector<std::string> &families() const { return m_families; }
    // The smallest rise a step counts at, which the moments were cut for: `fit`
    // and `crossValidate` must be asked for the same one.
    [[nodiscard]] double minStep() const { return m_minStep; }
    // Every family's cost between the moments a step began and ended, weighted
    // by API price, in millions of units.
    [[nodiscard]] std::vector<double> row(const Step &step, const Prices &prices) const;

  private:
    [[nodiscard]] double at(std::int64_t t, std::size_t family) const;
    std::vector<std::int64_t> m_moments;            // sorted, each once
    std::vector<std::string> m_families;            // sorted, each once
    std::vector<std::vector<double>> m_cumulative;  // by family, then by moment
    double m_minStep;
    bool m_finished = false;
};

// Walks the readings of the latest window, cuts them into steps where the
// official percentage rose by at least minStep (from 0% at the reset), sums
// the local cost of every step weighted by API price, and fits the one
// scale that turns cost into percentage points. Only the latest window
// counts: Anthropic changes the allotment from week to week, so other
// weeks' rates say nothing about this one. A step that rose far more
// than local usage explains was mostly someone else (another app, another
// machine), so it's dropped and the fit runs again.
Fit fit(const WindowSpec &window, const Prices &prices, const std::vector<Reading> &readings, const Usage &usage,
        double minStep);
// Whether a refit moved the rate of a window that was calibrated before by
// at least this factor, either way. Anthropic's allotment drifts by less than
// that within a week, so a bigger move means the earlier fit, and the shares
// worked out from it, were wrong.
constexpr double MaterialChange = 2.0;
[[nodiscard]] bool movedMaterially(const Fit &before, const Fit &after);
// Non-negative least squares for A x = y, small and dense; exposed for tests.
std::vector<double> nnls(const std::vector<std::vector<double>> &a, const std::vector<double> &y);

// Whether a reading is dated before the window it names began (by more than
// the sources' disagreement about a reset). A limit message never is.
[[nodiscard]] bool predatesItsWindow(const Reading &r, std::int64_t windowLength);

// Whether the readings after sorted[at] (sorted by time) contradict it: see
// the rule in calibration.cpp. The status line asks it before dating a reading.
[[nodiscard]] bool contradicted(const std::vector<Reading> &sorted, std::size_t at);

// The readings that can be true of a window of this length, in time order.
std::vector<Reading> credible(std::vector<Reading> readings, std::int64_t windowLength);

// Leave-one-out within one window: each step predicted by a fit of the
// window's other steps. Anthropic changes a plan's allotment from week to
// week but not within one, so a window's steps should agree with each
// other; how far off this is, is how far off the per-project shares are.
struct Check {
    Step step;
    double predicted = -1;
    int trainedOn = 0;
};
// How small a step still counts: `minStep` to build one (see fit), `minimum`
// to be held out and predicted.
struct StepLimits {
    double minStep;
    double minimum;
};
std::vector<Check> crossValidate(const WindowSpec &window, const Prices &prices, const std::vector<Reading> &readings,
                                 const Usage &usage, StepLimits limits);
}
