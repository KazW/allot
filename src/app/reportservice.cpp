#include "app/reportservice.h"

#include "app/attribution.h"
#include "app/calibration.h"
#include "domain/contract.h"
#include "domain/window.h"
#include "domain/pools.h"

#include <string_view>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <iterator>
#include <numeric>
#include <utility>

namespace {
// A store that can't save or read shares leaves the report as accurate as it
// can be from the transcripts, so it carries on; the first failure says so on
// stderr (the daemon would otherwise repeat it every tick).
void reportShareFailure(bool saving) {
    static std::atomic<bool> said{false};
    if (!said.exchange(true))
        allot::diagnose(saving ? "allot: can't save the held shares; reports go on without them\n"
                               : "allot: can't read the held shares; reports go on without them\n");
}

struct Row {
    std::int64_t ts = 0;
    std::string origin, project, family, model;  // origin: the project before any merge
    Tokens tokens;
    double units = 0;
};

// Whose usage is wanted: one account's, of one provider.
struct AccountScope {
    AccountScope() = delete;  // an aggregate, filled by brace initialisation (C++17)
    const std::string &provider;
    const std::string &account;
    const Attribution &attribution;
};

std::vector<Row> loadRows(const UsageReader &reader, const AccountScope &scope, std::int64_t since,
                          const Budgets *budgets = nullptr) {
    // A row is stored under a provider, and read back by its name.
    ALLOT_EXPECT(!scope.provider.empty());
    std::vector<Row> rows;
    const auto messages = reader.messages(scope.provider, since);
    rows.reserve(messages.size());
    for (const Message &m : messages) {
        // Most are other accounts': a row is only made for one that is kept.
        if (scope.attribution.account(m.session.value_or(""), m.ts) != scope.account)
            continue;
        Row r{m.ts, m.project, m.project, m.family.value_or(""), m.model.value_or(""), m.tokens, 0};
        if (budgets)
            r.project = budgets->resolve(r.project);
        r.units = r.tokens.units();
        rows.push_back(std::move(r));
    }
    // Rows are only ever left out.
    ALLOT_EXPECT(rows.size() <= messages.size());
    return rows;
}

std::vector<Reading> loadReadings(const UsageReader &reader, const AccountScope &scope, const WindowSpec &window,
                                  std::int64_t since) {
    // The query names its window; a provider's declarations always have an id and a length.
    ALLOT_EXPECT(!window.id.empty());
    ALLOT_EXPECT(window.length > 0);
    std::vector<Reading> kept;
    ReadingQuery query;
    query.provider = scope.provider;
    query.window = window.id;
    query.since = since;
    const auto rList = reader.readings(query);
    kept.reserve(rList.size());
    for (const Reading &r : rList) {
        // A limit message belongs to the account whose schedule its reset
        // matches, whoever the session was before.
        std::string owner = r.account;
        if (owner.empty() && r.source == Sources::LimitHit)
            owner = scope.attribution.owner(r.resetsAt);
        if (owner.empty())
            owner = scope.attribution.account(r.session, r.ts);
        if (owner == scope.account)
            kept.push_back(r);
    }
    ALLOT_EXPECT(kept.size() <= rList.size());
    // Some readings are not about the window they name (see Calibration::credible).
    return Calibration::credible(std::move(kept), window.length);
}

// What a window's fit is made from.
struct FitInputs {
    FitInputs() = delete;  // an aggregate, filled by brace initialisation (C++17)
    const std::string &provider;
    const std::string &account;
    const WindowSpec &window;
    const Prices &prices;
    const std::vector<Reading> &readings;
    const std::vector<Row> &rows;
    const CachedFit &cached;  // what the cache held when the rows were chosen for it (see rowsSince)
};

// Whether a cached fit still stands, so none is made from the responses.
[[nodiscard]] bool current(const CachedFit &cached, std::int64_t now) {
    return now - cached.at < 5LL * 60 * 1000 && now >= cached.at && !cached.fit.window.empty();
}

Fit cachedFit(FitCache &cache, const FitInputs &in, std::int64_t now, bool refit) {
    const std::string &provider = in.provider;
    const std::string &account = in.account;
    const WindowSpec &window = in.window;
    const std::vector<Row> &rows = in.rows;
    ALLOT_EXPECT(window.length > 0);
    const CachedFit &cached = in.cached;
    if (!refit && current(cached, now))
        return cached.fit;
    std::vector<Sample> samples;
    samples.reserve(rows.size());
    for (const auto &r : rows)
        if (window.counts(r.family))
            samples.push_back({r.ts, r.family, r.units});
    const Fit fit = Calibration::fit(window, in.prices, in.readings, samples, 1.0);
    // A fit is of the window it was asked for, from the responses that count in it.
    ALLOT_EXPECT(fit.window == window.id);
    ALLOT_EXPECT(samples.size() <= rows.size());
    // Shares only grow, so ones held from a fit that was far off would stay
    // far off for the week. Within a window's run the rate drifts by less than
    // a factor of two, so a bigger move means the earlier fit was wrong: the
    // shares worked out from it are dropped and rebuilt from this one.
    const bool wrong =
        cached.at > 0 && now - cached.at <= window.length && Calibration::movedMaterially(cached.fit, fit);
    if (wrong && !cache.clearShares(provider))
        reportShareFailure(false);
    cache.save(provider, account, window.id, {fit, now});
    return fit;
}

// The newest reading, whatever level the current one is taken from.
Reading newestReading(const std::vector<Reading> &readings) {
    Reading last = readings.front();
    for (const Reading &r : readings)
        if (r.ts >= last.ts)
            last = r;
    return last;
}

// The current level is the highest reading of the latest window, from when it
// was first reached: a session's status line can repeat an older, lower header.
Reading currentLevel(const std::vector<Reading> &readings, Reading last) {
    // The newest reading is one of them.
    ALLOT_EXPECT(!readings.empty());
    const double lowest = last.percent;
    for (const Reading &r : readings) {
        if (std::llabs(r.resetsAt - last.resetsAt) > 2LL * 3600 * 1000)
            continue;
        if (r.percent > last.percent + 1e-9 || (std::abs(r.percent - last.percent) < 1e-9 && r.ts < last.ts))
            last = r;
    }
    // The level only moves up (a reading within a rounding of it may stand in for it).
    ALLOT_EXPECT(last.percent >= lowest - 1e-9);
    return last;
}

// The level is as of the latest reading that agrees with it, not of when it
// was first reached: what was used since then is already in a reading that
// still shows it, so adding it again would count it twice. Sources round
// differently, so a reading within a point below the level agrees.
std::int64_t confirmedTime(const std::vector<Reading> &readings, const Reading &last) {
    std::int64_t confirmedAt = last.ts;
    for (const Reading &r : readings)
        if (std::llabs(r.resetsAt - last.resetsAt) <= 2LL * 3600 * 1000 && r.percent >= last.percent - 1.0)
            confirmedAt = std::max(confirmedAt, r.ts);
    return confirmedAt;
}

void fillWindow(WindowState &w, const std::vector<Reading> &readings, std::int64_t now) {
    // A window is filled once, from nothing, and has a length.
    ALLOT_EXPECT(!w.known);
    ALLOT_EXPECT(w.spec.length > 0);
    const std::int64_t length = w.spec.length;
    w.start = now - length;
    if (readings.empty())
        return;
    const Reading newest = newestReading(readings);
    w.lastSeenAt = newest.ts;
    const Reading last = currentLevel(readings, newest);
    const std::int64_t confirmedAt = confirmedTime(readings, last);
    w.reading = last.percent;
    w.readingAt = confirmedAt;
    w.resetsAt = w.spec.nextReset(last.resetsAt, now);
    // Only infer a level for the first scheduled window after a reading.
    if (last.resetsAt > 0 && (w.resetsAt == 0 || now >= last.resetsAt + length)) {
        // The window is over and nothing has read the next one. A window that
        // only starts with the next message can't be inferred.
        w.reading = -1;
        w.readingAt = 0;
        w.resetsAt = 0;
        // What was sent before the reset belongs to the window that ended.
        if (w.spec.reset == WindowSpec::Reset::OnUse)
            w.start = last.resetsAt;
        return;
    }
    if (last.resetsAt > 0 && now >= last.resetsAt) {
        // A scheduled window reset since the last reading: a new one began then.
        w.start = last.resetsAt;
        w.reading = 0;
        w.readingAt = last.resetsAt;
    } else if (last.resetsAt > 0) {
        w.start = last.resetsAt - length;
    }
    w.known = true;
    // A known window is not past its reset. The cases above settle that
    // from this same `now`: a reset already passed either returned or moved
    // the window on to the next one, so this holds whatever the reading said.
    ALLOT_EXPECT(w.resetsAt <= 0 || now < w.resetsAt);
}

// What a window is worked out from besides the responses.
struct WindowInputs {
    std::vector<Reading> readings;
    CachedFit cached;
};

// How far back the responses are needed. A fit made now learns from a month
// of them; without one, only those of the running windows count, from up to
// the two hours before that a reset may drift by (see tallyWindow).
std::int64_t rowsSince(const std::vector<WindowSpec> &windows, const std::vector<WindowInputs> &inputs,
                       std::int64_t now, bool refit) {
    ALLOT_EXPECT(inputs.size() == windows.size());
    const std::int64_t month = now - (31LL * 24 * 3600 * 1000);
    if (refit || std::any_of(inputs.cbegin(), inputs.cend(), [now](const WindowInputs &each) {
            return !current(each.cached, now);
        }))
        return month;
    std::int64_t since = now;
    for (std::size_t i = 0; i < windows.size(); ++i) {
        WindowState w;
        w.spec = windows[i];
        fillWindow(w, inputs[i].readings, now);
        since = std::min<std::int64_t>(since, w.start - (2LL * 3600 * 1000));
    }
    // Never further back than a fit reads.
    ALLOT_EXPECT(since <= now);
    return std::max(since, month);
}

// What the shares of a window are worked out from: each project's fresh share
// (`computed`, before merges), its unit counts by family, the fit that prices
// them, the scale, and the plan's reading (-1 when there is none).
struct ShareBasis {
    ShareBasis() = delete;  // an aggregate, filled by brace initialisation (C++17)
    const std::map<std::string, double> &computed;
    const std::map<std::string, std::map<std::string, double>> &units;
    const Fit &fit;
    const Prices &prices;
    double scale;
    double plan;
};

// What each project is given on top of its held share (`base`), before the
// plan's reading limits it.
struct Allocation {
    std::map<std::string, double> base;
    std::map<std::string, double> added;
    double held = 0;    // what retained projects already have
    double adding = 0;  // what new projects and new usage would add
};

// The value under a key, 0 when there is none.
template <typename Map> double valueOf(const Map &map, const std::string &key) {
    const auto found = map.find(key);
    return found != map.end() ? found->second : 0.0;
}

Allocation allocate(const std::set<std::string> &keys, const WindowShares &out, const ShareBasis &basis) {
    // `keys` holds every project that has a held share, and every one that has a fresh one.
    ALLOT_EXPECT(std::all_of(out.projects.cbegin(), out.projects.cend(),
                             [&keys](const auto &entry) { return keys.count(entry.first) > 0; }));
    const auto &computed = basis.computed;
    const auto &units = basis.units;
    Allocation a;
    for (const std::string &key : keys) {
        const auto held = out.projects.find(key);
        if (held == out.projects.end()) {
            a.base[key] = 0;
            a.added[key] = valueOf(computed, key);
            a.adding += a.added[key];
            continue;
        }
        a.base[key] = held->second.percent;
        a.held += a.base[key];
        const auto used = units.find(key);
        if (used != units.end())
            for (const auto &[family, counted] : used->second)
                if (const double more = counted - valueOf(held->second.counted, family); more > 0)
                    a.added[key] += basis.fit.percentFor(family, more, basis.prices) * basis.scale;
        a.adding += valueOf(a.added, key);
    }
    // Every key has a base, and no more than one addition.
    ALLOT_EXPECT(a.base.size() == keys.size());
    ALLOT_EXPECT(a.added.size() <= keys.size());
    return a;
}

// A held share can sit below what the fit now says the project used: the
// earlier reports ran on less of the reading or less imported usage (a
// first install reading weeks of history, the daemon catching up). Usage
// allot can see is not "elsewhere", so a share is lifted toward its fresh
// value with whatever the plan's reading still leaves. It is a floor,
// never a cut: nobody's falls, and the total stays within the reading.
std::map<std::string, double> liftToFresh(const std::set<std::string> &keys, const Allocation &a, double factor,
                                          const std::map<std::string, double> &computed, double plan) {
    // `factor` is the part of the new usage that the plan's reading has room for.
    ALLOT_EXPECT(factor >= 0 && factor <= 1);
    std::map<std::string, double> lift;
    if (plan < 0)
        return lift;
    double lifting = 0;
    for (const std::string &key : keys) {
        const double have = valueOf(a.base, key) + (valueOf(a.added, key) * factor);
        if (const double gap = valueOf(computed, key) - have; gap > 1e-9) {
            lift[key] = gap;
            lifting += gap;
        }
    }
    const double total = std::accumulate(keys.cbegin(), keys.cend(), 0.0, [&](double sum, const std::string &key) {
        return sum + (valueOf(a.base, key) + (valueOf(a.added, key) * factor));
    });
    const double room = std::max(0.0, plan - total);
    const double take = lifting > 0 ? std::min(1.0, room / lifting) : 0;
    for (auto &entry : lift)
        entry.second *= take;
    // A lift is a floor under a share, never a cut, for projects of `keys` only.
    ALLOT_EXPECT(std::all_of(lift.cbegin(), lift.cend(), [](const auto &entry) { return entry.second >= 0; }));
    ALLOT_EXPECT(lift.size() <= keys.size());
    return lift;
}

// A project's tokens only grow within a window, so its share does too. What a
// project had at the last report stays; what it used since is priced by the fit
// and split of now. Pricing all of it again would move a stopped project's
// share whenever the fit or the other projects did. Projects are held as they
// were before any merge. A project seen for the first time gets what the whole window's usage works out to now. The
// plan's reading is still the total: new usage only takes what is left of it, so shares don't add up to more than the
// plan has used, but nobody's falls below what they had.
WindowShares holdShares(const WindowShares &before, std::int64_t start, const ShareBasis &basis) {
    const auto &computed = basis.computed;
    const auto &units = basis.units;
    const double plan = basis.plan;
    WindowShares out;
    // Reset times drift by up to two hours between sources, so a window that
    // starts within that of the stored one is the same.
    const bool same = std::llabs(before.start - start) <= 2LL * 3600 * 1000;
    out.start = same ? before.start : start;
    if (same)
        out.projects = before.projects;
    std::set<std::string> keys;
    const auto keyOf = [](const auto &entry) { return entry.first; };
    std::transform(out.projects.cbegin(), out.projects.cend(), std::inserter(keys, keys.end()), keyOf);
    std::transform(computed.cbegin(), computed.cend(), std::inserter(keys, keys.end()), keyOf);
    const Allocation a = allocate(keys, out, basis);
    double factor = 1;
    // Nothing retained: the first report gets its normal allocation.
    if (plan >= 0 && a.adding > 0 && !out.projects.empty())
        factor = std::min(1.0, std::max(0.0, plan - a.held) / a.adding);
    // New usage is cut back to the room the reading leaves, never grown.
    ALLOT_EXPECT(factor >= 0 && factor <= 1);
    const std::map<std::string, double> lift = liftToFresh(keys, a, factor, computed, plan);
    for (const std::string &key : keys) {
        ProjectShare &share = out.projects[key];
        share.percent = valueOf(a.base, key) + (valueOf(a.added, key) * factor) + valueOf(lift, key);
        const auto used = units.find(key);
        if (used != units.end())
            for (const auto &[family, counted] : used->second)
                share.counted[family] = std::max(valueOf(share.counted, family), counted);
    }
    // A share for every project held or fresh, and no other.
    ALLOT_EXPECT(out.projects.size() == keys.size());
    return out;
}

// A window that starts with the next response and has ended: the one running
// now began with the first response after the last window's reset (or, when
// that window has run out too, with the first one after its end), and no
// response before that counts.
std::int64_t startOfUseWindow(const std::vector<Row> &rows, const WindowSpec &spec, std::int64_t since,
                              std::int64_t now) {
    // Only a window that starts with a response, and has a length, is found this way.
    ALLOT_EXPECT(spec.reset == WindowSpec::Reset::OnUse);
    ALLOT_EXPECT(spec.length > 0);
    std::vector<std::int64_t> times;
    for (const auto &r : rows)
        if (r.ts >= since && r.ts <= now && spec.counts(r.family))
            times.push_back(r.ts);
    std::sort(times.begin(), times.end());
    std::int64_t start = since;
    std::int64_t end = 0;  // 0: no window has started since the reset
    for (const std::int64_t t : std::as_const(times))
        if (end == 0 || t >= end) {
            start = t;
            end = t + spec.length;
        }
    // None has started, or the last has ended too: nothing is running, so nothing counts.
    const std::int64_t found = end == 0 || end <= now ? now + 1 : start;
    // The answer is a moment of a response in [since, now], or just past now.
    ALLOT_EXPECT(found == now + 1 || (found >= since && found <= now));
    return found;
}
}

CalibrationData ReportService::calibrationData(const std::string &account, const WindowSpec &window) const {
    ALLOT_EXPECT(window.length > 0);
    const std::int64_t now = m_clock.now();
    const Attribution attribution(m_provider.info(), m_reader, m_provider.plan(), m_provider.accounts());
    const std::int64_t since = now - (30LL * 24 * 3600 * 1000);
    CalibrationData data;
    const std::string provider = m_provider.info().id;
    const AccountScope scope{provider, account, attribution};
    data.readings = loadReadings(m_reader, scope, window, since);
    for (const Row &r : loadRows(m_reader, scope, since - (8LL * 24 * 3600 * 1000)))
        if (window.counts(r.family))
            data.samples.push_back({r.ts, r.family, r.units});
    return data;
}

namespace {
using Projects = std::map<std::string, ProjectUsage>;

// The projects are keyed by their own paths, whichever step added them.
[[nodiscard]] bool keyedByPath(const Projects &projects) {
    return std::all_of(projects.cbegin(), projects.cend(),
                       [](const auto &entry) { return entry.first == entry.second.path; });
}

// What one build reads from, so the steps below share it without long
// parameter lists.
struct BuildContext {
    const MeteredPlan &provider;
    const UsageReader &reader;
    FitCache &cache;
    const ProjectNames &names;
    const Budgets &budgets;
    const ReportRequest &request;
    const Attribution &attribution;
    const std::vector<Row> *rows = nullptr;
    std::string account;
    std::string primaryId;
    std::int64_t now = 0;
};

// One window's rows, folded: each project's estimated cost, the unit counts
// the held shares are made from, and the totals the scale is worked out from.
struct Tally {
    std::map<std::string, double> estimate;
    std::map<std::string, std::map<std::string, double>> units;  // by project before merging, then family
    std::map<std::string, double> original;                      // the cost of each of those
    WindowShares before;
    double local = 0;
    double sinceReading = 0;
};

Report startReport(const BuildContext &ctx) {
    // The primary id is one of the provider's windows.
    ALLOT_EXPECT(ctx.provider.info().window(ctx.primaryId) != nullptr);
    Report report;
    report.now = ctx.now;
    report.provider = ctx.provider.info().id;
    report.account = ctx.provider.accounts().accounts().get(ctx.account);
    if (report.account.id.empty())
        report.account = {ctx.account, ctx.account, {}, {}, false};
    // The primary window is decided once, with the provider's fallback to its
    // first window, and the report's windows say so: everything downstream
    // reads spec.primary and agrees with Report::primary().
    for (const WindowSpec &spec : ctx.provider.info().windows) {
        WindowState state;
        state.spec = spec;
        state.spec.primary = spec.id == ctx.primaryId;
        report.windows.push_back(state);
    }
    // Every window of the provider, exactly one of them primary (ids are unique).
    ALLOT_EXPECT(report.windows.size() == ctx.provider.info().windows.size());
    ALLOT_EXPECT(std::count_if(report.windows.cbegin(), report.windows.cend(),
                               [](const WindowState &w) { return w.spec.primary; })
                 == 1);
    return report;
}

void addTotals(const BuildContext &ctx, Projects &projects) {
    // The first step: it starts the list.
    ALLOT_EXPECT(projects.empty());
    for (const ProjectTotal &t : ctx.reader.projectTotals(ctx.provider.info().id)) {
        // A merged project's history counts under the project it was merged into.
        const std::string path = ctx.budgets.resolve(t.project);
        ProjectUsage &p = projects[path];
        p.path = path;
        p.total += t.tokens;
        p.lastActive = std::max(p.lastActive, t.lastActive);
    }
    ALLOT_EXPECT(keyedByPath(projects));
}

// A budget can name a project that hasn't run yet; so can a merge or a name.
void addKnownProjects(const Budgets &budgets, Projects &projects) {
    ALLOT_EXPECT(keyedByPath(projects));
    std::vector<std::string> known;
    known.reserve(budgets.merges().size() + budgets.names().size() + budgets.all().size());
    for (const auto &[from, into] : budgets.merges())
        known.push_back(into);
    for (const auto &[project, name] : budgets.names())
        known.push_back(project);
    for (const auto &[project, budget] : budgets.all())
        known.push_back(project);
    for (const std::string &path : known) {
        const std::string root = budgets.resolve(path);
        projects[root].path = root;
    }
    // Every name a budget, merge or display name mentions is listed, under its root.
    ALLOT_EXPECT(keyedByPath(projects));
    ALLOT_EXPECT(std::all_of(known.cbegin(), known.cend(),
                             [&](const std::string &path) { return projects.count(budgets.resolve(path)) > 0; }));
}

// A folder allot has no project for yet is one of its own, as long as no
// known project (or merged path) contains it.
void addDirectories(const BuildContext &ctx, Projects &projects) {
    ALLOT_EXPECT(keyedByPath(projects));
    const std::size_t before = projects.size();
    for (const std::string &directory : ctx.request.directories) {
        const auto covers = [&](const std::string &path) {
            return directory == path
                   || (directory.size() > path.size() && directory.compare(0, path.size(), path) == 0
                       && directory[path.size()] == '/');
        };
        std::vector<std::string> merged;
        merged.reserve(ctx.budgets.merges().size());
        for (const auto &[from, into] : ctx.budgets.merges())
            merged.push_back(from);
        const bool inside =
            std::any_of(projects.begin(), projects.end(), [&](const auto &entry) { return covers(entry.second.path); })
            || std::any_of(merged.begin(), merged.end(), covers);
        if (!inside)
            projects[directory].path = directory;
    }
    // At most one new project for each folder asked about.
    ALLOT_EXPECT(keyedByPath(projects));
    ALLOT_EXPECT(projects.size() <= before + ctx.request.directories.size());
}

// A project's name, merges and reserve mark, from the budgets and the folder.
void describeProject(const BuildContext &ctx, const std::string &path, ProjectUsage &project) {
    project.path = path;
    project.reserveUser = ctx.budgets.isReserveUser(path);
    project.renamed = !ctx.budgets.name(path).empty();
    project.name = project.renamed ? ctx.budgets.name(path) : ctx.names.displayName(path);
    project.merged = ctx.budgets.mergedInto(path);
    // What is merged here resolves here.
    ALLOT_EXPECT(std::all_of(project.merged.cbegin(), project.merged.cend(),
                             [&ctx, &path](const std::string &from) { return ctx.budgets.resolve(from) == path; }));
}

Projects collectProjects(const BuildContext &ctx) {
    Projects projects;
    addTotals(ctx, projects);
    addKnownProjects(ctx.budgets, projects);
    addDirectories(ctx, projects);
    for (auto &[path, project] : projects)
        describeProject(ctx, path, project);
    ALLOT_EXPECT(keyedByPath(projects));
    return projects;
}

// Fits the window and reads its state off the readings.
void readWindow(const BuildContext &ctx, WindowState &w, const WindowInputs &inputs) {
    const std::vector<Reading> &readings = inputs.readings;
    // The responses were loaded before any window is read.
    ALLOT_EXPECT(ctx.rows != nullptr);
    const std::string provider = ctx.provider.info().id;
    w.fit = cachedFit(ctx.cache,
                      {provider, ctx.account, w.spec, ctx.provider.info().prices, readings, *ctx.rows, inputs.cached},
                      ctx.now, ctx.request.refit);
    fillWindow(w, readings, ctx.now);
    if (!w.known && w.spec.reset == WindowSpec::Reset::OnUse && !readings.empty())
        w.start = startOfUseWindow(*ctx.rows, w.spec, w.start, ctx.now);
    // A window worked out from its first response still resets a length
    // later; alerts are told apart by that time, so each one gets its own.
    // It stays unknown: no reading says so.
    if (!w.known && w.spec.reset == WindowSpec::Reset::OnUse && !readings.empty() && w.start <= ctx.now) {
        w.resetsAt = w.start + w.spec.length;
        // Running now, on an account that read the window lately: one
        // that dropped it has only old readings, and no window runs.
        w.inferredActive = ctx.now - w.lastSeenAt <= 2 * w.spec.length;
    }
    // Only a window with no reading that starts with use is inferred.
    ALLOT_EXPECT(!w.inferredActive || (w.spec.reset == WindowSpec::Reset::OnUse && !w.known));
}

// Each project's cost in this window, in the fit's percentage points (or
// prior price units until it's calibrated).
Tally tallyWindow(const BuildContext &ctx, const WindowState &w, Projects &projects) {
    ALLOT_EXPECT(ctx.rows != nullptr);
    Tally t;
    // Retained counts were made from the stored window's start; resets drift
    // between sources, so count units from that same boundary.
    const bool trackable = w.resetsAt > 0;
    if (trackable)
        t.before = ctx.cache.loadShares(ctx.provider.info().id, ctx.account, w.spec.id);
    if (t.before.failed)
        reportShareFailure(false);
    const std::int64_t unitsFrom =
        t.before.start > 0 && std::llabs(t.before.start - w.start) <= 2LL * 3600 * 1000 ? t.before.start : w.start;
    for (const auto &r : *ctx.rows) {
        if (r.ts > ctx.now || !w.spec.counts(r.family))
            continue;
        if (r.ts >= unitsFrom)
            t.units[r.origin][r.family] += r.units;
        if (r.ts < w.start)
            continue;
        const double pct = w.fit.percentFor(r.family, r.units, ctx.provider.info().prices);
        t.estimate[r.project] += pct;
        t.original[r.origin] += pct;
        t.local += pct;
        if (r.ts > w.readingAt)
            t.sinceReading += pct;
        // Rows and totals are separate reads: a project that a rename or scan
        // committed in between has rows here and no total, so it starts here,
        // named and marked like any other.
        ProjectUsage &p = projects[r.project];
        if (p.path.empty())
            describeProject(ctx, r.project, p);
        p.windows[w.spec.id].tokens += r.tokens;
        if (w.spec.primary)
            p.primaryByModel[r.model] += r.tokens;
    }
    // Merging only joins projects, so there are no more estimates than origins,
    // and a project that has an estimate is listed.
    ALLOT_EXPECT(t.estimate.size() <= t.original.size());
    ALLOT_EXPECT(std::all_of(t.estimate.cbegin(), t.estimate.cend(),
                             [&projects](const auto &entry) { return projects.count(entry.first) > 0; }));
    return t;
}

// Sets the window's current and local totals; returns the factor the
// estimates are scaled by (-1: no reading at all, tokens only).
double scaleWindow(WindowState &w, const Tally &t) {
    double scale = 1;
    if (w.fit.calibrated) {
        // Usage after the last reading isn't in it yet; add what the fit
        // says it cost.
        w.current = w.known ? w.reading + t.sinceReading : t.local;
        if (t.local > w.current && t.local > 0)
            scale = w.current / t.local;
        w.local = t.local * scale;
        w.elsewhere = std::max(0.0, w.current - w.local);
    } else if (w.known) {
        // Uncalibrated: everything on the plan is split among local
        // projects by price ratio, and nothing is called elsewhere.
        w.current = w.reading;
        scale = t.local > 0 ? w.current / t.local : 0;
        w.local = w.current;
    } else {
        scale = -1;  // No reading at all: tokens only.
    }
    // A window with no reading carries none, a calibrated scale only scales
    // down, and nothing is called elsewhere below zero.
    ALLOT_EXPECT(w.known || w.reading == -1);
    ALLOT_EXPECT(scale <= 1 || !w.fit.calibrated);
    ALLOT_EXPECT(w.elsewhere >= 0);
    return scale;
}

// A share only grows within a window (see holdShares).
WindowShares holdWindowShares(const BuildContext &ctx, const WindowState &w, const Tally &t, double scale) {
    // Only a window with a run, and a scale to price its usage by, holds shares.
    ALLOT_EXPECT(scale >= 0);
    ALLOT_EXPECT(w.resetsAt > 0);
    std::map<std::string, double> computed;
    for (const auto &[origin, cost] : t.original)
        computed.insert_or_assign(origin, cost * scale);
    WindowShares held = holdShares(
        t.before, w.start, {computed, t.units, w.fit, ctx.provider.info().prices, scale, w.known ? w.current : -1});
    held.generation = t.before.generation;
    // Report what was stored: another report may have spent the room
    // the reading leaves first, and what is saved is what later reports
    // will see.
    if (!(held == t.before)) {
        const WindowShares saved =
            ctx.cache.saveShares(ctx.provider.info().id, ctx.account, w.spec.id, held, w.known ? w.current : -1);
        if (saved.failed)
            reportShareFailure(true);
        else
            held = saved;
    }
    // A report is never made from a failed read.
    ALLOT_EXPECT(!held.failed);
    return held;
}

// The plan-wide reserve in this window; a followed one holds only where the
// account has the window, like a followed share.
void applyReserve(const BuildContext &ctx, WindowState &w) {
    ALLOT_EXPECT(!ctx.primaryId.empty());
    const Budget reserve = ctx.budgets.reserve();
    const std::string primary = ctx.primaryId;
    w.reserve = reserve.effective(w.spec.id, primary);
    if (reserve.follows(w.spec.id, primary)) {
        if (w.available())
            w.reserveFollows = ctx.primaryId;
        else
            w.reserve = -1;
    }
    // A followed reserve is a set one, and the primary window follows nothing.
    ALLOT_EXPECT(w.reserveFollows.empty() || w.reserve >= 0);
    ALLOT_EXPECT(w.reserveFollows.empty() || w.spec.id != ctx.primaryId);
}

// Each project's budget in the window.
void applyBudget(const BuildContext &ctx, const WindowState &w, const std::string &path, WindowUsage &u) {
    ALLOT_EXPECT(!ctx.primaryId.empty());
    const Budgets::Applied applied = ctx.budgets.applied(path);
    u.budgetDefault = applied.byDefault;
    const Budget b = applied.budget;
    const std::string primary = ctx.primaryId;
    u.budget = b.effective(w.spec.id, primary);
    if (b.follows(w.spec.id, primary)) {
        // A followed share holds only where the account has the window.
        if (w.available())
            u.budgetFollows = ctx.primaryId;
        else
            u.budget = -1;
    }
    // A followed budget is a set one, and the primary window follows nothing.
    ALLOT_EXPECT(u.budgetFollows.empty() || u.budget >= 0);
    ALLOT_EXPECT(u.budgetFollows.empty() || w.spec.id != ctx.primaryId);
}

// Shares are held by the project as it was before merges, so an unmerge gives
// each back its own; a merged one is their sum.
double heldPercent(const Budgets &budgets, const WindowShares &held, const std::string &path) {
    double percent = 0;
    for (const auto &[project, share] : held.projects)
        if (budgets.resolve(project) == path)
            percent += share.percent;
    return percent;
}

// How a window's usage is divided: the tally, the shares held against it (none
// when it has no fixed run) and the scale.
struct Division {
    const Tally &tally;
    const WindowShares *held = nullptr;
    double scale = 0;
};

// Gives each project its percent, reserve and budget in the window; returns
// the total given out.
double assignUsage(const BuildContext &ctx, const WindowState &w, Projects &projects, const Division &d) {
    const Tally &t = d.tally;
    const WindowShares *held = d.held;
    const double scale = d.scale;
    const std::string_view reserveState = w.reserveState();
    ALLOT_EXPECT(keyedByPath(projects));
    double given = 0;
    for (auto &[path, project] : projects) {
        WindowUsage &u = project.windows[w.spec.id];
        u.percent = held ? heldPercent(ctx.budgets, *held, path) : (scale < 0 ? -1 : valueOf(t.estimate, path) * scale);
        if (!project.reserveUser && (reserveState == "ok" || reserveState == "near" || reserveState == "reached")) {
            u.reserve = reserveState == "ok" ? std::string() : std::string(reserveState);
            u.reserveRoom = std::max(0.0, w.reserveLine() - w.current);
        }
        given += std::max(0.0, u.percent);
        applyBudget(ctx, w, path, u);
        // The reserve holds against projects that may not use it.
        ALLOT_EXPECT(!project.reserveUser || u.reserve.empty());
    }
    ALLOT_EXPECT(given >= 0);
    return given;
}

void buildWindow(const BuildContext &ctx, WindowState &w, const WindowInputs &inputs, Projects &projects) {
    ALLOT_EXPECT(ctx.rows != nullptr);
    ALLOT_EXPECT(w.spec.length > 0);
    readWindow(ctx, w, inputs);
    const Tally tally = tallyWindow(ctx, w, projects);
    const double scale = scaleWindow(w, tally);
    // A window with no fixed run, where nothing says when it resets, has
    // nothing to hold shares against.
    const bool tracked = scale >= 0 && w.resetsAt > 0;
    WindowShares held;
    if (tracked)
        held = holdWindowShares(ctx, w, tally, scale);
    applyReserve(ctx, w);
    const double given = assignUsage(ctx, w, projects, {tally, tracked ? &held : nullptr, scale});
    if (tracked && w.fit.calibrated) {
        w.local = given;
        w.elsewhere = std::max(0.0, w.current - w.local);
    }
    // Usage no project explains is a part of the plan's, not a debt.
    ALLOT_EXPECT(w.elsewhere >= 0);
}

void sortProjects(Report &report, const std::string &primary) {
    ALLOT_EXPECT(!primary.empty());
    const auto ranked = [&](const ProjectUsage &a, const ProjectUsage &b) {
        // Share of the plan first (it weighs models by price); raw cost when
        // there is no reading to share out yet.
        const WindowUsage x = a.usage(primary);
        const WindowUsage y = b.usage(primary);
        if (x.percent != y.percent)
            return x.percent > y.percent;
        if (x.tokens.units() != y.tokens.units())
            return x.tokens.units() > y.tokens.units();
        if (a.lastActive != b.lastActive)
            return a.lastActive > b.lastActive;
        return a.path < b.path;  // a stable order for projects that tie
    };
    std::sort(report.projects.begin(), report.projects.end(), ranked);
    // The last tie-break is the path, so it must tell every two projects apart.
    std::set<std::string> paths;
    std::transform(report.projects.cbegin(), report.projects.cend(), std::inserter(paths, paths.end()),
                   [](const ProjectUsage &p) { return p.path; });
    ALLOT_EXPECT(paths.size() == report.projects.size());
}
}

Report ReportService::build(const Budgets &budgets, const ReportRequest &request) const {
    // A provider declares at least one window, the first being the primary one by default.
    ALLOT_EXPECT(!m_provider.info().windows.empty());
    const std::int64_t now = m_clock.now();
    const std::string account = request.account.empty() ? m_provider.accounts().currentAccount() : request.account;
    const Attribution attribution(m_provider.info(), m_reader, m_provider.plan(), m_provider.accounts());
    const std::string provider = m_provider.info().id;
    const AccountScope scope{provider, account, attribution};
    const std::vector<WindowSpec> &windows = m_provider.info().windows;
    std::vector<WindowInputs> inputs;
    inputs.reserve(windows.size());
    std::transform(windows.cbegin(), windows.cend(), std::back_inserter(inputs), [&](const WindowSpec &spec) {
        return WindowInputs{loadReadings(m_reader, scope, spec, now - (30LL * 24 * 3600 * 1000)),
                            m_cache.load(provider, account, spec.id)};
    });
    const std::vector<Row> rows = loadRows(m_reader, scope, rowsSince(windows, inputs, now, request.refit), &budgets);
    const BuildContext ctx{m_provider, m_reader,    m_cache, m_names, budgets,
                           request,    attribution, &rows,   account, m_provider.info().primary().id,
                           now};
    Report report = startReport(ctx);
    Projects projects = collectProjects(ctx);
    // Each merged path points straight at the project it ends up in, so a
    // chain resolves in one step.
    for (const auto &[from, into] : budgets.merges())
        report.merges.insert_or_assign(from, budgets.resolve(from));
    for (std::size_t i = 0; i < report.windows.size(); ++i)
        buildWindow(ctx, report.windows[i], inputs[i], projects);
    for (const auto &[path, project] : projects)
        report.projects.push_back(project);
    sortProjects(report, ctx.primaryId);
    // One entry for each project and merge, and a window for each of the provider's.
    ALLOT_EXPECT(report.projects.size() == projects.size());
    ALLOT_EXPECT(report.merges.size() == budgets.merges().size());
    ALLOT_EXPECT(report.windows.size() == m_provider.info().windows.size());
    return report;
}

TokenReports tokenReports(const UsageReader &reader, const std::string &provider, const Clock &clock,
                          const std::map<std::string, std::string> &aliases) {
    ALLOT_EXPECT(!provider.empty());
    std::map<std::string, std::map<std::string, ProjectUsage>> totals;
    for (const Message &message : reader.messages(provider, 0)) {
        const std::string account = message.recordedAccount.value_or("");
        auto &project = totals[account.empty() ? "unknown" : fleetAccount(aliases, account)][message.project];
        project.name = project.path = message.project;
        project.total += message.tokens;
        project.lastActive = std::max(project.lastActive, message.ts);
        if (message.model && !message.model->empty())
            project.primaryByModel[*message.model] += message.tokens;
    }
    TokenReports reports;
    const auto now = clock.now();
    for (auto &[account, projects] : totals) {
        Report &report = reports[account];
        report.provider = provider;
        report.now = now;
        report.account = {account, account, "", "", false};
        for (auto &[path, project] : projects)
            report.projects.push_back(std::move(project));
    }
    ALLOT_EXPECT(reports.size() == totals.size());
    return reports;
}
