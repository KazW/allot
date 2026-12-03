#include "app/reportservice.h"

#include "app/attribution.h"
#include "app/calibration.h"
#include "domain/contract.h"
#include "domain/window.h"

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
    std::string session;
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
    std::vector<Row> rows;
    const auto messages = reader.messages(scope.provider, since);
    rows.reserve(messages.size());
    for (const Message &m : messages) {
        Row r{m.ts,
              m.project,
              m.project,
              m.family.value_or(""),
              m.model.value_or(""),
              m.tokens,
              0,
              m.session.value_or("")};
        if (scope.attribution.account(r.session, r.ts) != scope.account)
            continue;
        if (budgets)
            r.project = budgets->resolve(r.project);
        r.units = r.tokens.units();
        rows.push_back(r);
    }
    return rows;
}

std::vector<Reading> loadReadings(const UsageReader &reader, const AccountScope &scope, const WindowSpec &window,
                                  std::int64_t since) {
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
};

Fit cachedFit(FitCache &cache, const FitInputs &in, std::int64_t now, bool refit) {
    const std::string &provider = in.provider;
    const std::string &account = in.account;
    const WindowSpec &window = in.window;
    const std::vector<Row> &rows = in.rows;
    const CachedFit cached = cache.load(provider, account, window.id);
    if (!refit && now - cached.at < 5LL * 60 * 1000 && now >= cached.at && !cached.fit.window.empty())
        return cached.fit;
    std::vector<Sample> samples;
    samples.reserve(rows.size());
    for (const auto &r : rows)
        if (window.counts(r.family))
            samples.push_back({r.ts, r.family, r.units});
    const Fit fit = Calibration::fit(window, in.prices, in.readings, samples, 1.0);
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
    for (const Reading &r : readings) {
        if (std::llabs(r.resetsAt - last.resetsAt) > 2LL * 3600 * 1000)
            continue;
        if (r.percent > last.percent + 1e-9 || (std::abs(r.percent - last.percent) < 1e-9 && r.ts < last.ts))
            last = r;
    }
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
    w.resetsAt = last.resetsAt;
    if (last.resetsAt > 0 && now >= last.resetsAt
        && (w.spec.reset == WindowSpec::Reset::OnUse || now >= last.resetsAt + length)) {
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
        w.resetsAt = last.resetsAt + length;
        w.reading = 0;
        w.readingAt = last.resetsAt;
    } else if (last.resetsAt > 0) {
        w.start = last.resetsAt - length;
    }
    w.known = true;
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
    const std::map<std::string, double> lift = liftToFresh(keys, a, factor, computed, plan);
    for (const std::string &key : keys) {
        ProjectShare &share = out.projects[key];
        share.percent = valueOf(a.base, key) + (valueOf(a.added, key) * factor) + valueOf(lift, key);
        const auto used = units.find(key);
        if (used != units.end())
            for (const auto &[family, counted] : used->second)
                share.counted[family] = std::max(valueOf(share.counted, family), counted);
    }
    return out;
}

// A window that starts with the next response and has ended: the one running
// now began with the first response after the last window's reset (or, when
// that window has run out too, with the first one after its end), and no
// response before that counts.
std::int64_t startOfUseWindow(const std::vector<Row> &rows, const WindowSpec &spec, std::int64_t since,
                              std::int64_t now) {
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
    return end == 0 || end <= now ? now + 1 : start;
}
}

CalibrationData ReportService::calibrationData(const std::string &account, const WindowSpec &window) const {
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

// What one build reads from, so the steps below share it without long
// parameter lists.
struct BuildContext {
    const Provider &provider;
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
    return report;
}

void addTotals(const BuildContext &ctx, Projects &projects) {
    for (const ProjectTotal &t : ctx.reader.projectTotals(ctx.provider.info().id)) {
        // A merged project's history counts under the project it was merged into.
        const std::string path = ctx.budgets.resolve(t.project);
        ProjectUsage &p = projects[path];
        p.path = path;
        p.total += t.tokens;
        p.lastActive = std::max(p.lastActive, t.lastActive);
    }
}

// A budget can name a project that hasn't run yet; so can a merge or a name.
void addKnownProjects(const Budgets &budgets, Projects &projects) {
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
}

// A folder allot has no project for yet is one of its own, as long as no
// known project (or merged path) contains it.
void addDirectories(const BuildContext &ctx, Projects &projects) {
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
}

Projects collectProjects(const BuildContext &ctx) {
    Projects projects;
    addTotals(ctx, projects);
    addKnownProjects(ctx.budgets, projects);
    addDirectories(ctx, projects);
    for (auto &[path, project] : projects) {
        project.reserveUser = ctx.budgets.isReserveUser(path);
        project.renamed = !ctx.budgets.name(path).empty();
        project.name = project.renamed ? ctx.budgets.name(path) : ctx.names.displayName(path);
        project.merged = ctx.budgets.mergedInto(path);
    }
    return projects;
}

// Fits the window and reads its state off the readings.
void readWindow(const BuildContext &ctx, WindowState &w, const std::vector<Reading> &readings) {
    const std::string provider = ctx.provider.info().id;
    w.fit = cachedFit(ctx.cache, {provider, ctx.account, w.spec, ctx.provider.info().prices, readings, *ctx.rows},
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
}

// Each project's cost in this window, in the fit's percentage points (or
// prior price units until it's calibrated).
Tally tallyWindow(const BuildContext &ctx, const WindowState &w, Projects &projects) {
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
        ProjectUsage &p = projects[r.project];
        p.windows[w.spec.id].tokens += r.tokens;
        if (w.spec.primary)
            p.primaryByModel[r.model] += r.tokens;
    }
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
    return scale;
}

// A share only grows within a window (see holdShares).
WindowShares holdWindowShares(const BuildContext &ctx, const WindowState &w, const Tally &t, double scale) {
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
    return held;
}

// The plan-wide reserve in this window; a followed one holds only where the
// account has the window, like a followed share.
void applyReserve(const BuildContext &ctx, WindowState &w) {
    const Budget reserve = ctx.budgets.reserve();
    const std::string primary = ctx.primaryId;
    w.reserve = reserve.effective(w.spec.id, primary);
    if (reserve.follows(w.spec.id, primary)) {
        if (w.available())
            w.reserveFollows = ctx.primaryId;
        else
            w.reserve = -1;
    }
}

// Each project's budget in the window.
void applyBudget(const BuildContext &ctx, const WindowState &w, const std::string &path, WindowUsage &u) {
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
    }
    return given;
}

void buildWindow(const BuildContext &ctx, WindowState &w, Projects &projects) {
    const std::string provider = ctx.provider.info().id;
    const std::vector<Reading> readings =
        loadReadings(ctx.reader, {provider, ctx.account, ctx.attribution}, w.spec, ctx.now - (30LL * 24 * 3600 * 1000));
    readWindow(ctx, w, readings);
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
}

void sortProjects(Report &report, const std::string &primary) {
    std::sort(report.projects.begin(), report.projects.end(), [&](const ProjectUsage &a, const ProjectUsage &b) {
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
    });
}
}

Report ReportService::build(const Budgets &budgets, const ReportRequest &request) const {
    const std::int64_t now = m_clock.now();
    const std::string account = request.account.empty() ? m_provider.accounts().currentAccount() : request.account;
    const Attribution attribution(m_provider.info(), m_reader, m_provider.plan(), m_provider.accounts());
    // A month of this account's responses covers the current windows and
    // the history the calibration learns from (limit hits included).
    const std::string provider = m_provider.info().id;
    const std::vector<Row> rows =
        loadRows(m_reader, {provider, account, attribution}, now - (31LL * 24 * 3600 * 1000), &budgets);
    const BuildContext ctx{m_provider, m_reader,    m_cache, m_names, budgets,
                           request,    attribution, &rows,   account, m_provider.info().primary().id,
                           now};
    Report report = startReport(ctx);
    Projects projects = collectProjects(ctx);
    // Each merged path points straight at the project it ends up in, so a
    // chain resolves in one step.
    for (const auto &[from, into] : budgets.merges())
        report.merges.insert_or_assign(from, budgets.resolve(from));
    for (WindowState &window : report.windows)
        buildWindow(ctx, window, projects);
    for (const auto &[path, project] : projects)
        report.projects.push_back(project);
    sortProjects(report, ctx.primaryId);
    return report;
}
