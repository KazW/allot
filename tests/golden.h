#pragma once

// A seeded history, and the text of every report built from it. The report
// numbers are recorded in tests/golden/history.txt and every change to how the
// reports are made must reproduce them: same text, floating point within 1e-9.
// `ALLOT_GOLDEN_UPDATE=1 mise run test-unit` rewrites the record; do that only
// for a change that is meant to move the numbers.

#include <QString>
#include <QStringList>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "app/projectnames.h"
#include "app/reportservice.h"
#include "app/weekservice.h"
#include "domain/budgets.h"
#include "fakes.h"

namespace golden {
inline constexpr std::int64_t Hour = 3600LL * 1000;
inline constexpr std::int64_t Day = 24 * Hour;
inline constexpr std::int64_t Week = 7 * Day;
inline constexpr std::int64_t Now = 1'800'000'000'000;

// A small generator, so the history is the same on every platform.
class Lcg {
  public:
    explicit Lcg(std::uint64_t seed) : m_state(seed) {}
    // A number in [0, bound).
    std::int64_t below(std::int64_t bound) {
        m_state = (m_state * 6364136223846793005ULL) + 1442695040888963407ULL;
        return static_cast<std::int64_t>((m_state >> 33U) % static_cast<std::uint64_t>(bound));
    }

  private:
    std::uint64_t m_state;
};

// Two accounts, sessions that switch between them, a limit message, projects
// that were merged, and a month of responses with readings that rise with them.
struct World {
    FakeUsageStore store;
    FakeFitCache cache;
    FakeProvider provider;
    FakeWorkspaces workspaces;
    ProjectNames names{workspaces};
    FakeClock clock{Now};
    std::int64_t mainReset = Now + (2 * Day);
    std::int64_t altReset = Now + (5 * Day) + Hour;

    World() {
        provider.declared.prices.byFamily = {{"light", 1}, {"mid", 3}, {"heavy", 5}};
        WindowSpec use;
        use.id = "fake.use";
        use.label = "use";
        use.shortLabel = "u";
        use.limitName = "use";
        use.budgetName = "Use limit";
        use.length = 5 * Hour;
        use.reset = WindowSpec::Reset::OnUse;
        use.modelFilter = "heavy";
        provider.declared.windows.push_back(use);
        provider.account.known =
            Accounts{{{"main", "Main", "/home/main", "Max", true}, {"alt", "Alt", "/home/alt", "Pro", false}}, "main"};
        provider.account.spans["s3"] = {{Now - (40 * Day), "main"}, {Now - (20 * Day), "alt"}};
        provider.account.spans["s4"] = {{Now - (40 * Day), "alt"}, {Now - (10 * Day), "main"}};
        provider.account.spans["s2"] = {{Now - (40 * Day), "alt"}};
        store.sessions.append({"s5", "alt", Now - (5 * Day), "fake"});
        fillResponses();
        fillReadings();
    }

    // The account a session ran as at a moment, as the spans above say.
    static std::string_view accountOf(const std::string &session, std::int64_t ts) {
        if (session == "s2" || (session == "s5" && ts >= Now - (5 * Day)))
            return "alt";
        if (session == "s3")
            return ts >= Now - (20 * Day) ? "alt" : "main";
        if (session == "s4")
            return ts >= Now - (10 * Day) ? "main" : "alt";
        return "main";
    }

    void fillResponses() {
        Lcg random(20261206);
        const std::array<std::string, 6> projects{"/w/app", "/w/old", "/w/tmp", "/w/api", "/w/docs", "/w/wt/feature"};
        const std::array<std::string, 3> families{"light", "mid", "heavy"};
        for (int i = 0; i < 4200; ++i) {
            Message m;
            // A month and a bit back, with a few responses at the very same moment.
            m.ts = Now - (random.below(36 * Day) / 1000 * 1000);
            if (i % 97 == 0 && i > 0)
                m.ts = store.responses.back().ts;
            m.project = projects.at(static_cast<std::size_t>(random.below(6)));
            m.session = "s" + std::to_string(random.below(6));
            if (i % 211 == 0)
                m.session.reset();
            const std::string &family = families.at(static_cast<std::size_t>(random.below(3)));
            m.family = family;
            m.model = "model-" + family;
            if (i % 307 == 0) {
                m.family.reset();
                m.model.reset();
            }
            if (i % 5 == 0)
                m.model = "model-" + families.at(static_cast<std::size_t>(random.below(3))) + "-b";
            m.tokens = {random.below(900), random.below(4000), random.below(3000), random.below(1500),
                        random.below(80000)};
            store.responses.append(m);
        }
    }

    // The first reset at or after a moment, on the schedule with one at `reset`.
    static std::int64_t resetAfter(std::int64_t reset, std::int64_t length, std::int64_t t) {
        return reset - (((reset - t) / length) * length);
    }

    // A reading of the week or the day every two hours, from each source, for one account.
    void readWindow(const std::string &account, const std::string &window, std::int64_t length, std::int64_t reset,
                    double rate) {
        double level = 0;
        std::int64_t resetsAt = 0;
        for (std::int64_t t = Now - (30 * Day); t <= Now; t += 2 * Hour) {
            double cost = 0;
            for (const Message &m : std::as_const(store.responses))
                if (m.ts > t - (2 * Hour) && m.ts <= t && accountOf(m.session.value_or(""), m.ts) == account)
                    cost += m.tokens.units();
            if (const std::int64_t next = resetAfter(reset, length, t); next != resetsAt) {
                resetsAt = next;
                level = 0;
            }
            level = std::min(100.0, level + (cost * rate));
            Reading r;
            r.ts = t;
            r.window = window;
            r.percent = std::floor(level * 10) / 10;
            r.resetsAt = resetsAt;
            r.source = "poll";
            r.account = account;
            r.provider = "fake";
            store.stored.append(r);
            if (t % (4 * Hour) == 0) {
                r.ts += 1000;
                r.percent = std::floor(level);
                r.source = "statusline";
                r.account.clear();
                r.session = account == "main" ? "s0" : "s2";
                store.stored.append(r);
            }
        }
    }

    void fillReadings() {
        double totalUnits = 0;
        for (const Message &m : std::as_const(store.responses))
            if (m.ts > Now - Week && accountOf(m.session.value_or(""), m.ts) == "main")
                totalUnits += m.tokens.units();
        const double weekRate = 60 / totalUnits;
        readWindow("main", "fake.week", Week, mainReset, weekRate);
        readWindow("alt", "fake.week", Week, altReset, weekRate * 1.7);
        readWindow("main", "fake.day", Day, Now + (4 * Hour), weekRate * 6);
        // An on-use window that ended, and a limit message that names the alt account.
        Reading ended;
        ended.ts = Now - (8 * Hour);
        ended.window = "fake.use";
        ended.percent = 40;
        ended.resetsAt = ended.ts + (5 * Hour);
        ended.source = "poll";
        ended.account = "main";
        ended.provider = "fake";
        store.stored.append(ended);
        Reading hit;
        hit.ts = Now - (30 * Hour);
        hit.window = "fake.week";
        hit.percent = 100;
        hit.resetsAt = altReset - Week;
        hit.source = std::string(Sources::LimitHit);
        hit.session = "s2";
        hit.provider = "fake";
        store.stored.append(hit);
    }

    static Budgets budgets() {
        Budgets b;
        static_cast<void>(b.merge("/w/old", "/w/app"));
        static_cast<void>(b.merge("/w/tmp", "/w/old"));
        b.setName("/w/api", "The API");
        Budget budget;
        budget.setShare("fake.week", 30);
        b.set("/w/app", budget);
        b.setReserveUser("/w/docs", true);
        return b;
    }
};

// The lines of a record: a key, a tab and a value.
class Record {
  public:
    void add(const QString &key, const QString &value) { m_lines.append(key + "\t" + value); }
    void add(const QString &key, const std::string &value) { add(key, QString::fromStdString(value)); }
    void add(const QString &key, double value) { add(key, QString::number(value, 'g', 17)); }
    void add(const QString &key, std::int64_t value) { add(key, QString::number(value)); }
    void add(const QString &key, int value) { add(key, QString::number(value)); }
    void add(const QString &key, bool value) { add(key, value ? QStringLiteral("true") : QStringLiteral("false")); }
    void tokens(const QString &key, const Tokens &t) {
        add(key + ".input", t.input);
        add(key + ".output", t.output);
        add(key + ".cw5m", t.cacheWrite5m);
        add(key + ".cw1h", t.cacheWrite1h);
        add(key + ".cr", t.cacheRead);
    }
    [[nodiscard]] const QStringList &lines() const { return m_lines; }

  private:
    QStringList m_lines;
};

inline void recordWindow(Record &out, const QString &key, const WindowState &w) {
    out.add(key + ".known", w.known);
    out.add(key + ".current", w.current);
    out.add(key + ".reading", w.reading);
    out.add(key + ".readingAt", w.readingAt);
    out.add(key + ".start", w.start);
    out.add(key + ".resetsAt", w.resetsAt);
    out.add(key + ".local", w.local);
    out.add(key + ".elsewhere", w.elsewhere);
    out.add(key + ".lastSeenAt", w.lastSeenAt);
    out.add(key + ".inferredActive", w.inferredActive);
    out.add(key + ".reserve", w.reserve);
    out.add(key + ".fit.window", w.fit.window);
    out.add(key + ".fit.intervals", w.fit.intervals);
    out.add(key + ".fit.outliers", w.fit.outliers);
    out.add(key + ".fit.rmse", w.fit.rmse);
    out.add(key + ".fit.calibrated", w.fit.calibrated);
    for (const auto &[family, rate] : w.fit.perUnit)
        out.add(key + ".fit.perUnit." + QString::fromStdString(family), rate);
}

inline void recordProject(Record &out, const QString &key, const ProjectUsage &p) {
    out.add(key + ".name", p.name);
    out.add(key + ".lastActive", p.lastActive);
    out.add(key + ".reserveUser", p.reserveUser);
    out.tokens(key + ".total", p.total);
    for (const std::string &from : p.merged)
        out.add(key + ".merged", from);
    for (const auto &[window, usage] : p.windows) {
        const QString at = key + "." + QString::fromStdString(window);
        out.add(at + ".percent", usage.percent);
        out.add(at + ".budget", usage.budget);
        out.add(at + ".reserveRoom", usage.reserveRoom);
        out.tokens(at + ".tokens", usage.tokens);
    }
    for (const auto &[model, tokens] : p.primaryByModel)
        out.tokens(key + ".byModel." + QString::fromStdString(model), tokens);
}

inline void recordReport(Record &out, const QString &key, const Report &r) {
    out.add(key + ".now", r.now);
    out.add(key + ".account", r.account.id);
    for (const WindowState &w : r.windows)
        recordWindow(out, key + ".window." + QString::fromStdString(w.spec.id), w);
    // The projects in the order the report lists them.
    int rank = 0;
    for (const ProjectUsage &p : r.projects)
        recordProject(out, key + ".project." + QString::number(rank++) + "." + QString::fromStdString(p.path), p);
    for (const auto &[from, into] : r.merges)
        out.add(key + ".merge." + QString::fromStdString(from), into);
}

inline void recordWeek(Record &out, const QString &key, const WeekReport &w) {
    out.add(key + ".error", w.error);
    out.add(key + ".offset", w.offset);
    out.add(key + ".start", w.start);
    out.add(key + ".end", w.end);
    out.add(key + ".hasEarlier", w.hasEarlier);
    out.add(key + ".known", w.known);
    out.add(key + ".calibrated", w.calibrated);
    out.add(key + ".percent", w.percent);
    out.add(key + ".local", w.local);
    out.add(key + ".elsewhere", w.elsewhere);
    out.tokens(key + ".tokens", w.tokens);
    int rank = 0;
    for (const WeekProject &p : w.projects) {
        const QString at = key + ".project." + QString::number(rank++) + "." + QString::fromStdString(p.path);
        out.add(at + ".name", p.name);
        out.add(at + ".percent", p.percent);
        out.add(at + ".tokenShare", p.tokenShare);
        out.tokens(at + ".tokens", p.tokens);
        for (const auto &[model, tokens] : p.byModel)
            out.tokens(at + ".byModel." + QString::fromStdString(model), tokens);
    }
}
}  // namespace golden
