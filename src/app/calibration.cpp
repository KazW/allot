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
#include <tuple>
#include <utility>

namespace Calibration {
namespace {
// Sources disagree about a reset by up to two hours (see steps).
constexpr std::int64_t ResetSkew = 2LL * 3600 * 1000;
}

// A reading dated before the window it names began (by more than the sources'
// disagreement) is not about that window: a status line has been seen
// reporting last week's level under this week's reset.
bool predatesItsWindow(const Reading &r, std::int64_t windowLength) {
    return r.source != Sources::LimitHit && r.resetsAt > 0 && r.ts + ResetSkew < r.resetsAt - windowLength;
}

bool movedMaterially(const Fit &before, const Fit &after) {
    if (!before.calibrated || !after.calibrated)
        return false;
    return std::any_of(after.perUnit.cbegin(), after.perUnit.cend(), [&before](const auto &entry) {
        const auto earlier = before.perUnit.find(entry.first);
        if (earlier == before.perUnit.end() || earlier->second <= 0 || entry.second <= 0)
            return false;
        const double ratio = entry.second / earlier->second;
        return ratio >= MaterialChange || ratio <= 1 / MaterialChange;
    });
}

std::vector<double> nnls(const std::vector<std::vector<double>> &a, const std::vector<double> &y) {
    // One target for each row, and every row as wide as the first.
    ALLOT_EXPECT(a.size() == y.size());
    const std::size_t n = a.empty() ? 0 : a.front().size();
    ALLOT_EXPECT(std::all_of(a.cbegin(), a.cend(), [n](const std::vector<double> &row) { return row.size() == n; }));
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
    // One scale for each column, none of them negative: that is the clamp.
    ALLOT_EXPECT(std::all_of(x.cbegin(), x.cend(), [](double scale) { return scale >= 0; }));
    return x;
}

namespace {
// One session's reading is a glitch when others, soon after, all sit this far
// below it: a stale status line is a point or two behind, not this many.
constexpr std::int64_t ContradictionSpan = 30LL * 60 * 1000;
constexpr double ContradictionGap = 3;
constexpr int Contradictors = 3;

// Follows the plan's own record through one window's readings, in time order,
// to tell where a new run starts. A limit message is not part of the record.
class PlanRecord {
  public:
    // Takes the window's next reading; true when the record fell to it by more
    // than a stale reading's gap.
    [[nodiscard]] bool fellTo(const Reading &r) {
        if (!r.session.empty() || r.source == Sources::LimitHit)
            return false;
        const bool fell = m_level >= 0 && r.percent < m_level - ContradictionGap;
        m_level = r.percent;
        return fell;
    }

  private:
    double m_level = -1;  // the record's last reading; -1 before the first
};

[[nodiscard]] bool sameOrigin(const Reading &a, const Reading &b) {
    return a.session == b.session && a.source == b.source;
}
}

// Whether the readings that follow r contradict it: from another origin,
// within ContradictionSpan, all far below it (one near it and it may be
// right). Three such readings do it. So does one of the plan's own record
// (no session): a status line that wakes after hours idle is dated by the
// session's last response, so it files the plan's level of now in the past,
// and the plan's record, read all along, is what shows that level was not
// reached then. A session's reading is never set aside by fewer than three
// of other sessions', and a reading of the plan's record only by three.
bool contradicted(const std::vector<Reading> &sorted, std::size_t at) {
    // `at` is a reading of the list, and the ones after it are the later ones.
    ALLOT_EXPECT(at < sorted.size());
    ALLOT_EXPECT(at == 0 || sorted[at - 1].ts <= sorted[at].ts);
    const Reading &r = sorted[at];
    if (r.source == Sources::LimitHit)
        return false;
    int below = 0;
    int belowInThePlansRecord = 0;
    for (std::size_t i = at + 1; i < sorted.size() && sorted[i].ts - r.ts <= ContradictionSpan; ++i) {
        const Reading &other = sorted[i];
        if (sameOrigin(r, other) || std::llabs(other.resetsAt - r.resetsAt) > ResetSkew)
            continue;
        if (other.percent > r.percent - ContradictionGap)
            return false;
        ++below;
        if (other.session.empty())
            ++belowInThePlansRecord;
    }
    return below >= Contradictors || (belowInThePlansRecord > 0 && !r.session.empty());
}

namespace {
// One way to end a rising chain at a reading. A chain is judged against its
// own highest level (a stale status line sits a point or two under that, never
// further), so which chain is best depends on where it tops out: a shorter
// chain with a lower top can win later, and each reading keeps every chain
// that no other beats on both length and top.
struct Chain {
    std::size_t count = 0;
    std::size_t plan = 0;  // how many of them are the plan's own record
    double top = 0;        // the highest level in it
    std::size_t prev = 0;  // the member the chain came from; its own index when it starts there
    std::size_t prevState = 0;
};

// Chains kept for one reading at most, so the work stays quadratic however
// the readings fall.
constexpr std::size_t ChainsPerReading = 8;

[[nodiscard]] bool better(const Chain &a, const Chain &b) {
    return std::tie(a.count, a.plan) > std::tie(b.count, b.plan);
}

// Whether a chain topping out at `top` can go on with r. A status line can be
// a point or two behind the plan (ContradictionGap), so a session's reading
// may sit that far under the top; the plan's own record is the account's truth
// and may not.
[[nodiscard]] bool follows(double top, const Reading &r) {
    return r.percent >= top - (r.session.empty() ? 0 : ContradictionGap);
}

// Keeps, in place, the chains no other beats on count (and the plan's share)
// and top together: sorted by top, each one must be better than every lower
// one. At most ChainsPerReading are left, the longest.
void keepUnbeaten(std::vector<Chain> &chains) {
    std::sort(chains.begin(), chains.end(),
              [](const Chain &a, const Chain &b) { return a.top != b.top ? a.top < b.top : better(a, b); });
    std::size_t kept = 0;
    for (std::size_t i = 0; i < chains.size(); ++i)
        if (kept == 0 || better(chains[i], chains[kept - 1]))
            chains[kept++] = chains[i];
    chains.resize(kept);
    if (kept > ChainsPerReading)
        chains.erase(chains.begin(), chains.end() - static_cast<std::ptrdiff_t>(ChainsPerReading));
    ALLOT_EXPECT(!chains.empty() && chains.size() <= ChainsPerReading);
}

// Adds to `chains` every way to go on with reading j (r) from the chains the
// readings before it hold (stored, held[i] of them from i * ChainsPerReading).
void extendEarlier(const std::vector<Chain> &stored, const std::vector<std::size_t> &held, std::size_t upTo,
                   const Reading &r, std::vector<Chain> &chains) {
    ALLOT_EXPECT(upTo < held.size());
    ALLOT_EXPECT(stored.size() == held.size() * ChainsPerReading);
    const std::size_t own = r.session.empty() ? 1U : 0U;
    for (std::size_t from = 0; from < upTo; ++from) {
        for (std::size_t state = 0; state < held[from]; ++state) {
            const Chain &earlier = stored[(from * ChainsPerReading) + state];
            if (follows(earlier.top, r))
                chains.push_back(
                    {earlier.count + 1, earlier.plan + own, std::max(earlier.top, r.percent), from, state});
        }
    }
}

// The longest chain among members [from, to) of one window (`members` are
// indexes into `sorted`), marked in `inChain` at the members' positions. Ties
// go to the chain with more of the plan's own record. Quadratic in the
// window's readings, which number a few thousand at most; the storage for
// every reading's chains, and the scratch list, is allocated before the loop.
void markLongestRise(const std::vector<Reading> &sorted, const std::vector<std::size_t> &members, std::size_t from,
                     std::size_t to, std::vector<bool> &inChain) {
    ALLOT_EXPECT(from < to && to <= members.size() && inChain.size() == members.size());
    const std::size_t n = to - from;
    std::vector<Chain> stored(n * ChainsPerReading);  // a reading's chains start at its index times ChainsPerReading
    std::vector<std::size_t> held(n, 0);              // how many of them it has
    std::vector<Chain> chains;
    chains.reserve(1 + (n * ChainsPerReading));
    std::size_t last = 0;
    std::size_t lastState = 0;
    for (std::size_t j = 0; j < n; ++j) {
        const Reading &r = sorted[members[from + j]];
        const std::size_t own = r.session.empty() ? 1U : 0U;
        chains.clear();
        chains.push_back(Chain{1, own, r.percent, j, 0});
        extendEarlier(stored, held, j, r, chains);
        keepUnbeaten(chains);
        held[j] = chains.size();
        for (std::size_t k = 0; k < chains.size(); ++k) {
            stored[(j * ChainsPerReading) + k] = chains[k];
            if (!better(stored[(last * ChainsPerReading) + lastState], chains[k])) {
                last = j;
                lastState = k;
            }
        }
    }
    // Each step goes to an earlier member, so the walk ends within n steps.
    std::size_t at = last;
    std::size_t state = lastState;
    for (std::size_t step = 0; step < n; ++step) {
        inChain[from + at] = true;
        const Chain &c = stored[(at * ChainsPerReading) + state];
        if (c.prev == at)
            break;
        at = c.prev;
        state = c.prevState;
    }
    const Chain &longest = stored[(last * ChainsPerReading) + lastState];
    ALLOT_EXPECT(longest.count >= 1 && longest.count <= n);
}

// Where the window's readings split into runs that each rise. The plan's own
// record falling by more than a stale reading's gap is the plan resetting
// (a provider can bank a reset that drops a window back to 0%): what was
// reached before it stays true, so the runs are kept apart. Everything else
// that falls is a reading that can't be true with the others, and the run it
// is in drops it. Returns the member each run starts at, and the end.
std::vector<std::size_t> runStarts(const std::vector<Reading> &sorted, const std::vector<std::size_t> &members) {
    std::vector<std::size_t> starts{0};
    PlanRecord record;
    for (std::size_t k = 0; k < members.size(); ++k) {
        const Reading &r = sorted[members[k]];
        if (!record.fellTo(r))
            continue;
        starts.push_back(k);
    }
    starts.push_back(members.size());
    ALLOT_EXPECT(starts.size() >= 2 && starts.back() == members.size());
    return starts;
}

// Whether the plan's own record, among members [from, to), disagrees with the
// session's reading at k: it read higher before it (the reading is stale by more
// than a lag) or lower after it (the level was never reached). The record is
// the account's truth, so such a reading is the one that goes.
[[nodiscard]] bool outranked(const std::vector<Reading> &sorted, const std::vector<std::size_t> &members,
                             std::size_t from, std::size_t to, std::size_t k) {
    ALLOT_EXPECT(from <= k && k < to && to <= members.size());
    const Reading &r = sorted[members[k]];
    if (r.session.empty())
        return false;
    for (std::size_t j = from; j < to; ++j) {
        const Reading &plan = sorted[members[j]];
        if (!plan.session.empty())
            continue;
        if (j < k ? r.percent < plan.percent - ContradictionGap : r.percent > plan.percent)
            return true;
    }
    return false;
}

// One run's members that stay: the chain among what the plan's record does not
// outrank, and the status lines a point or two behind it, which are stale rather
// than wrong. Marked in `keep` at the members' positions.
void keepsOfRun(const std::vector<Reading> &sorted, const std::vector<std::size_t> &members, std::size_t from,
                std::size_t to, std::vector<bool> &keep) {
    ALLOT_EXPECT(from < to && to <= members.size() && keep.size() == members.size());
    // Readings that never fall are one chain, and none outranks another: all
    // stay, as the search below would find in quadratic time. Most runs are so.
    const auto first = members.cbegin() + static_cast<std::ptrdiff_t>(from);
    const auto end = members.cbegin() + static_cast<std::ptrdiff_t>(to);
    if (std::is_sorted(first, end,
                       [&sorted](std::size_t a, std::size_t b) { return sorted[a].percent < sorted[b].percent; })) {
        std::fill(keep.begin() + static_cast<std::ptrdiff_t>(from), keep.begin() + static_cast<std::ptrdiff_t>(to),
                  true);
        return;
    }
    std::vector<bool> out(members.size(), false);
    std::vector<std::size_t> standing;
    standing.reserve(to - from);
    for (std::size_t k = from; k < to; ++k) {
        out[k] = outranked(sorted, members, from, to, k);
        if (!out[k])
            standing.push_back(members[k]);
    }
    // The record's readings are never outranked, so something always stands
    // when the run holds one; otherwise the run is all session lines and none is.
    std::vector<bool> inChain(standing.size(), false);
    if (!standing.empty())
        markLongestRise(sorted, standing, 0, standing.size(), inChain);
    double top = -1;
    std::size_t at = 0;
    for (std::size_t k = from; k < to; ++k) {
        if (out[k])
            continue;
        const Reading &r = sorted[members[k]];
        if (inChain[at++]) {
            keep[k] = true;
            top = std::max(top, r.percent);
        } else if (top >= 0 && !r.session.empty() && r.percent <= top && r.percent >= top - ContradictionGap) {
            keep[k] = true;
        }
    }
    ALLOT_EXPECT(at == standing.size());
}

// Marks the members of one window that stay, run by run.
std::vector<bool> keepsOfWindow(const std::vector<Reading> &sorted, const std::vector<std::size_t> &members) {
    std::vector<bool> keep(members.size(), false);
    const std::vector<std::size_t> starts = runStarts(sorted, members);
    for (std::size_t run = 0; run + 1 < starts.size(); ++run)
        if (starts[run] < starts[run + 1])
            keepsOfRun(sorted, members, starts[run], starts[run + 1], keep);
    ALLOT_EXPECT(keep.size() == members.size());
    return keep;
}

// The readings of each window (one reset, within ResetSkew), as indexes into
// the time-sorted list. A limit message is a fact and a reading with no reset
// belongs to no window, so neither is in any.
std::vector<std::vector<std::size_t>> windowsOf(const std::vector<Reading> &sorted) {
    constexpr auto None = static_cast<std::size_t>(-1);
    std::vector<std::size_t> owner(sorted.size(), None);
    std::vector<std::int64_t> resets;
    resets.reserve(sorted.size());
    std::vector<std::size_t> sizes;
    sizes.reserve(sorted.size());
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        const Reading &r = sorted[i];
        if (r.source == Sources::LimitHit || r.resetsAt <= 0)
            continue;
        const auto same = std::find_if(resets.cbegin(), resets.cend(), [&r](std::int64_t reset) {
            return std::llabs(reset - r.resetsAt) <= ResetSkew;
        });
        owner[i] = static_cast<std::size_t>(same - resets.cbegin());
        if (same == resets.cend()) {
            resets.push_back(r.resetsAt);
            sizes.push_back(0);
        }
        ++sizes[owner[i]];
    }
    std::vector<std::vector<std::size_t>> windows(resets.size());
    for (std::size_t w = 0; w < windows.size(); ++w)
        windows[w].reserve(sizes[w]);
    for (std::size_t i = 0; i < sorted.size(); ++i)
        if (owner[i] != None)
            windows[owner[i]].push_back(i);
    ALLOT_EXPECT(windows.size() == resets.size());
    return windows;
}

// Usage never goes down within a window, so readings that can't all be true
// together are not: what stays is the largest set that rises (a wrong high
// reading early on would otherwise hide every real one below it until the true
// usage passed it). contradicted() only sees a glitch when others follow soon
// after, from another origin; this sees one however far off the readings that
// disagree with it are. The older test stays because it speaks for a single
// plan reading against a single session's, which a count can't settle.
std::vector<Reading> keepRising(const std::vector<Reading> &sorted) {
    std::vector<bool> drop(sorted.size(), false);
    for (const std::vector<std::size_t> &members : windowsOf(sorted)) {
        const std::vector<bool> keep = keepsOfWindow(sorted, members);
        for (std::size_t k = 0; k < members.size(); ++k)
            drop[members[k]] = !keep[k];
    }
    std::vector<Reading> kept;
    kept.reserve(sorted.size());
    for (std::size_t i = 0; i < sorted.size(); ++i)
        if (!drop[i])
            kept.push_back(sorted[i]);
    // Readings are only ever set aside, so what is kept is in time order still.
    ALLOT_EXPECT(kept.size() <= sorted.size());
    return kept;
}

// One pass over readings already sorted by time: each is judged against the
// set as it stands.
std::vector<Reading> credibleOnce(const std::vector<Reading> &readings, std::int64_t windowLength) {
    ALLOT_EXPECT(windowLength > 0);
    ALLOT_EXPECT(std::is_sorted(readings.cbegin(), readings.cend(),
                                [](const Reading &a, const Reading &b) { return a.ts < b.ts; }));
    // Foreign readings only give way when the window has readings of its own:
    // a window known only by early ones keeps them (the first anchors it).
    const auto ownsWindow = [&](const Reading &r) {
        return std::any_of(readings.cbegin(), readings.cend(), [&](const Reading &o) {
            return !predatesItsWindow(o, windowLength) && std::llabs(o.resetsAt - r.resetsAt) <= ResetSkew;
        });
    };
    std::vector<Reading> kept;
    kept.reserve(readings.size());
    for (std::size_t i = 0; i < readings.size(); ++i)
        if (!contradicted(readings, i) && !(predatesItsWindow(readings[i], windowLength) && ownsWindow(readings[i])))
            kept.push_back(readings[i]);
    // Readings are only ever set aside, so what is kept is in time order still.
    ALLOT_EXPECT(kept.size() <= readings.size());
    kept = keepRising(kept);
    ALLOT_EXPECT(
        std::is_sorted(kept.cbegin(), kept.cend(), [](const Reading &a, const Reading &b) { return a.ts < b.ts; }));
    return kept;
}
}

std::vector<Reading> credible(std::vector<Reading> readings, std::int64_t windowLength) {
    // Readings come from outside (plan, transcripts, stored rows): one with a
    // number that can't be real is skipped, not trusted.
    readings.erase(std::remove_if(readings.begin(), readings.end(), [](const Reading &r) { return !r.plausible(); }),
                   readings.end());
    // Readings at one instant sort the same whatever order they came in: a
    // session's before the plan's record (so the record, which can contradict
    // it, comes after), then by session, source and level.
    const auto earlier = [](const Reading &a, const Reading &b) {
        if (a.ts != b.ts)
            return a.ts < b.ts;
        const bool planA = a.session.empty();
        const bool planB = b.session.empty();
        return std::tie(planA, a.session, a.source, a.percent) < std::tie(planB, b.session, b.source, b.percent);
    };
    // A store hands them over in order already, and moving them about is what costs here.
    if (!std::is_sorted(readings.cbegin(), readings.cend(), earlier))
        std::sort(readings.begin(), readings.end(), earlier);
    ALLOT_EXPECT(windowLength > 0);
    // Setting one reading aside can leave another contradicted (or alone in a
    // window), so passes repeat until nothing more goes: the result is its own
    // fixed point, and filtering it again, as the report and the fit both do,
    // changes nothing. Each pass removes at least one reading or ends the loop.
    const std::size_t passes = readings.size();
    for (std::size_t pass = 0; pass < passes; ++pass) {
        std::vector<Reading> next = credibleOnce(readings, windowLength);
        if (next.size() == readings.size())
            break;
        readings = std::move(next);
    }
    // What is left is in time order.
    ALLOT_EXPECT(std::is_sorted(readings.cbegin(), readings.cend(),
                                [](const Reading &a, const Reading &b) { return a.ts < b.ts; }));
    return readings;
}

std::vector<Reading> latestRun(const std::vector<Reading> &readings) {
    ALLOT_EXPECT(std::is_sorted(readings.cbegin(), readings.cend(),
                                [](const Reading &a, const Reading &b) { return a.ts < b.ts; }));
    std::vector<Reading> run;
    if (readings.empty())
        return run;
    const std::int64_t resetsAt = readings.back().resetsAt;
    run.reserve(readings.size());
    PlanRecord record;
    for (const Reading &r : readings) {
        if (std::llabs(r.resetsAt - resetsAt) > ResetSkew)
            continue;
        if (record.fellTo(r))
            run.clear();
        run.push_back(r);
    }
    // The newest reading is always in the latest run.
    ALLOT_EXPECT(!run.empty() && run.back().ts == readings.back().ts);
    return run;
}

std::vector<Step> steps(std::vector<Reading> readings, double minStep, std::int64_t windowLength) {
    // A window has a length: a zero one would put every start at its reset.
    // Provider declarations are program constants (a test pins them), not input.
    ALLOT_EXPECT(windowLength > 0);
    readings = credible(std::move(readings), windowLength);
    std::vector<Step> out;
    std::int64_t resetsAt = 0;
    std::int64_t anchorAt = 0;
    double anchor = -1;
    double level = -1;
    PlanRecord record;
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
            record = PlanRecord();
            const std::int64_t start = r.resetsAt - windowLength;
            anchor = level = 0;
            anchorAt = start;
            if (r.ts < start || r.resetsAt <= 0) {
                anchor = level = r.percent;
                anchorAt = r.ts;
            }
        }
        // The plan's record fell within the window: what climbs from here is a
        // new run, and no step spans the fall.
        if (record.fellTo(r)) {
            anchor = level = r.percent;
            anchorAt = r.ts;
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
    // A reading closes at most one step.
    ALLOT_EXPECT(out.size() <= readings.size());
    return out;
}

namespace {
// Each family's cost between two times, from running totals.
struct Usage {
    std::vector<std::string> families;  // sorted, each once
    std::vector<std::int64_t> times;
    std::vector<std::vector<double>> cumulative;  // by family, then by sample
    const Prices &m_prices;

    Usage(const std::vector<Sample> &given, const Prices &prices) : m_prices(prices) {
        // at() searches the times, so they are put oldest first here rather
        // than trusting the order the samples came in.
        std::vector<Sample> samples(given);
        std::stable_sort(samples.begin(), samples.end(), [](const Sample &a, const Sample &b) { return a.ts < b.ts; });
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
        // A running total for every family at every sample, and each family once.
        ALLOT_EXPECT(times.size() == given.size());
        ALLOT_EXPECT(std::is_sorted(times.begin(), times.end()));
        ALLOT_EXPECT(std::all_of(cumulative.cbegin(), cumulative.cend(), [&samples](const std::vector<double> &column) {
            return column.size() == samples.size();
        }));
        ALLOT_EXPECT(std::adjacent_find(families.begin(), families.end()) == families.end());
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

// Scales each row and its target by one over the square root of the row's
// cost: weighted least squares with a variance that grows with the cost.
void weighByCost(std::vector<std::vector<double>> &rows, std::vector<double> &targets) {
    ALLOT_EXPECT(rows.size() == targets.size());
    for (std::size_t r = 0; r < rows.size(); ++r) {
        const double cost = std::accumulate(rows[r].cbegin(), rows[r].cend(), 0.0);
        const double weight = cost > 0 ? 1.0 / std::sqrt(cost) : 1.0;
        // A weight keeps the row's sign and never zeroes it out.
        ALLOT_EXPECT(weight > 0);
        std::transform(rows[r].cbegin(), rows[r].cend(), rows[r].begin(),
                       [weight](double cell) { return cell * weight; });
        targets[r] *= weight;
    }
}

// Fits rows to deltas with one pass of outlier removal: a step that rose far
// more than local usage explains was mostly someone else (another app, another
// machine), so it's dropped and the fit runs again.
std::vector<double> robustFit(const std::vector<std::vector<double>> &rows, const std::vector<double> &deltas,
                              int *kept, int *outliers, double *rmse) {
    // The results go somewhere, and every row has its delta.
    ALLOT_EXPECT(kept != nullptr && outliers != nullptr && rmse != nullptr);
    ALLOT_EXPECT(rows.size() == deltas.size());
    // A step's noise grows with the usage in it (its ends are a status line's
    // seconds or a poll's minutes off, and a point is the finest reading), so
    // rows are weighted by one over their cost, which makes a single column's
    // scale the points that rose over the cost that was spent. Plain least
    // squares lets the few busiest steps, where a boundary a few minutes off
    // moves the most usage, set the scale: on a week of real readings it
    // came out 14% low and called the difference elsewhere.
    const auto solve = [](const std::vector<std::vector<double>> &a, const std::vector<double> &y, double *error) {
        std::vector<std::vector<double>> weighted(a);
        std::vector<double> target(y);
        weighByCost(weighted, target);
        const std::vector<double> x = nnls(weighted, target);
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
    // Every step is either kept or an outlier, never both and never neither.
    ALLOT_EXPECT(static_cast<std::size_t>(*kept) + static_cast<std::size_t>(*outliers) == rows.size());
    return x;
}
}

std::vector<Check> crossValidate(const WindowSpec &window, const Prices &prices, const std::vector<Reading> &readings,
                                 const std::vector<Sample> &samples, StepLimits limits) {
    ALLOT_EXPECT(window.length > 0);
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
        // The held-out step is never among the ones that train the fit.
        ALLOT_EXPECT(rows.size() < all.size());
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
    // At most one check for each step.
    ALLOT_EXPECT(checks.size() <= all.size());
    return checks;
}

Fit fit(const WindowSpec &window, const Prices &prices, const std::vector<Reading> &readings,
        const std::vector<Sample> &samples, double minStep) {
    ALLOT_EXPECT(window.length > 0);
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
    // A rate for each family the samples name, and no negative one.
    ALLOT_EXPECT(result.perUnit.size() == usage.families.size());
    ALLOT_EXPECT(std::all_of(result.perUnit.cbegin(), result.perUnit.cend(),
                             [](const auto &entry) { return entry.second >= 0; }));
    return result;
}
}
