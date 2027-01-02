#pragma once

// Test doubles for the ports in src/domain/: each is the smallest working
// stand-in, so a service can be tested without files, a database, processes
// or the clock. Where a port has a real adapter (the SQLite store, the
// budgets file), the adapter's own tests hold it to the same behavior.

#include "qtstd.h"
#include "domain/account_source.h"
#include "domain/integration.h"
#include "domain/plan_source.h"
#include "domain/provider.h"
#include "domain/budget_store.h"
#include "domain/clock.h"
#include "domain/cursor_store.h"
#include "domain/fit_cache.h"
#include "domain/notification_log.h"
#include "domain/notifier.h"
#include "domain/project_resolver.h"
#include "domain/project_key_store.h"
#include "domain/scan_ledger.h"
#include "domain/usage_source.h"
#include "domain/usage_store.h"
#include "domain/workspace_probe.h"

#include <QHash>
#include <QSet>
#include <QVector>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include "domain/fleet.h"
#include "infra/curl/fleetclient.h"
#include "domain/hub_store.h"
#include "domain/push_outbox.h"
#include <stdexcept>
#include <streambuf>
#include <tuple>
#include <string>
#include <vector>
#include <utility>

// A clock that says whatever the test set it to.
class FakeClock : public Clock {
  public:
    explicit FakeClock(std::int64_t now = 0) : m_now(now) {}
    void set(std::int64_t now) { m_now = now; }
    [[nodiscard]] std::int64_t now() const override { return m_now; }

  private:
    std::int64_t m_now;
};

// A notifier that keeps what it was asked to send.
class FakeNotifier : public Notifier {
  public:
    void notify(const Notification &notification) override { sent.append(notification); }
    QVector<Notification> sent;
};

// Usage and readings held in memory, with the SQLite store's rules: one
// reading per (ts, source, window), one row per (session, account).
class FakeUsageStore : public UsageStore {
  public:
    QVector<Message> responses;
    QVector<Reading> stored;
    QVector<SessionAccount> sessions;
    std::vector<SeatChange> seats;
    mutable int messageReads = 0;                                                  // how often responses were asked for
    mutable std::int64_t earliestRead = std::numeric_limits<std::int64_t>::max();  // and since when, at the earliest

    [[nodiscard]] std::vector<Message> messages(const std::string & /*provider*/, std::int64_t since) const override {
        ++messageReads;
        earliestRead = std::min(earliestRead, since);
        std::vector<Message> found;
        for (const Message &m : responses)
            if (m.ts >= since)
                found.push_back(m);
        std::sort(found.begin(), found.end(), [](const Message &a, const Message &b) { return a.ts < b.ts; });
        return found;
    }

    [[nodiscard]] std::vector<Message> messagesOf(const std::string &provider,
                                                  const std::set<std::string> &projects) const override {
        std::vector<Message> found = messages(provider, 0);
        found.erase(std::remove_if(found.begin(), found.end(),
                                   [&projects](const Message &m) { return projects.count(m.project) == 0; }),
                    found.end());
        return found;
    }

    [[nodiscard]] std::vector<ProjectTotal> projectTotals(const std::string & /*provider*/) const override {
        std::map<std::string, ProjectTotal> totals;  // ordered, so the result is the same every time
        for (const Message &m : responses) {
            ProjectTotal &t = totals[m.project];
            t.project = m.project;
            t.tokens += m.tokens;
            t.lastActive = std::max(t.lastActive, m.ts);
        }
        std::vector<ProjectTotal> found;
        found.reserve(totals.size());
        for (const auto &entry : totals)
            found.push_back(entry.second);
        return found;
    }

    [[nodiscard]] std::int64_t lastMessageAt(const std::string & /*provider*/,
                                             const std::string &session) const override {
        std::int64_t last = 0;
        for (const Message &m : responses)
            if (m.session.value_or("") == session)
                last = std::max(last, m.ts);
        return last;
    }

    [[nodiscard]] std::int64_t firstMessageAt(const std::string & /*provider*/) const override {
        std::int64_t first = 0;
        for (const Message &m : responses)
            first = first == 0 ? m.ts : std::min(first, m.ts);
        return first;
    }

    [[nodiscard]] std::vector<Reading> readings(const ReadingQuery &query) const override {
        std::vector<Reading> found;
        for (const Reading &r : stored) {
            if (r.provider != query.provider || r.window != query.window || r.ts < query.since)
                continue;
            if ((!query.source.empty() && r.source != query.source) || (query.withAccount && r.account.empty())
                || (query.withReset && r.resetsAt <= 0) || (query.atLeast >= 0 && r.percent < query.atLeast))
                continue;
            found.push_back(r);
        }
        std::sort(found.begin(), found.end(), [](const Reading &a, const Reading &b) { return a.ts < b.ts; });
        if (query.newest) {
            std::map<std::string, std::int64_t> last;
            for (const Reading &r : found)
                last[r.account] = r.ts;
            found.erase(std::remove_if(found.begin(), found.end(),
                                       [&last](const Reading &r) { return r.ts != last.at(r.account); }),
                        found.end());
        }
        return found;
    }

    [[nodiscard]] std::optional<Reading> latestReading(const Reading &series) const override {
        std::optional<Reading> latest;
        for (const Reading &r : stored)
            if (r.provider == series.provider && r.window == series.window && r.source == series.source
                && r.account == series.account && r.session == series.session && (!latest || r.ts > latest->ts))
                latest = r;
        return latest;
    }

    [[nodiscard]] std::vector<SessionAccount> sessionAccounts(const std::string &provider) const override {
        std::vector<SessionAccount> found;
        for (const SessionAccount &s : sessions)
            if (s.provider == provider)
                found.push_back(s);
        return found;
    }

    [[nodiscard]] std::vector<SeatChange> seatChanges(const std::string &provider) const override {
        std::vector<SeatChange> found;
        for (const SeatChange &s : seats)
            if (s.provider == provider)
                found.push_back(s);
        std::sort(found.begin(), found.end(),
                  [](const SeatChange &a, const SeatChange &b) { return a.since < b.since; });
        return found;
    }

    bool observeSeat(const std::string &provider, const SeatObserver &observer) override {
        const std::vector<SeatChange> added = observer(seatChanges(provider));
        seats.insert(seats.end(), added.cbegin(), added.cend());
        return !added.empty();
    }

    bool insertReading(const Reading &reading) override {
        for (const Reading &r : std::as_const(stored))
            if (r.provider == reading.provider && r.ts == reading.ts && r.source == reading.source
                && r.window == reading.window)
                return false;
        stored.append(reading);
        return true;
    }

    void recordSession(const SessionAccount &session) override {
        for (const SessionAccount &s : std::as_const(sessions))
            if (s.provider == session.provider && s.session == session.session && s.account == session.account)
                return;
        sessions.append(session);
    }
};

// Fits and shares kept in memory; saves counts how often a report fitted again.
class FakeFitCache : public FitCache {
  public:
    QHash<QString, CachedFit> fits;
    QHash<QString, WindowShares> shares;
    int saves = 0;
    int clears = 0;
    std::int64_t generation = 0;  // bumped by a test to stand for a repair of the usage rows
    bool failShares = false;      // makes shares unreadable and unsavable, like a broken store

    static QString keyOf(const std::string &provider, const std::string &account, const std::string &window) {
        return toQt(provider) + "." + toQt(account) + "." + toQt(window);
    }

    [[nodiscard]] CachedFit load(const std::string &provider, const std::string &account,
                                 const std::string &window) const override {
        return fits.value(keyOf(provider, account, window));
    }
    void save(const std::string &provider, const std::string &account, const std::string &window,
              const CachedFit &cached) override {
        fits.insert(keyOf(provider, account, window), cached);
        ++saves;
    }
    [[nodiscard]] WindowShares loadShares(const std::string &provider, const std::string &account,
                                          const std::string &window) const override {
        WindowShares found = shares.value(keyOf(provider, account, window));
        found.failed = failShares;
        found.generation = generation;
        return found;
    }
    [[nodiscard]] bool clearShares(const std::string & /*provider*/) override {
        shares.clear();
        ++generation;
        ++clears;
        return true;
    }
    WindowShares saveShares(const std::string &provider, const std::string &account, const std::string &window,
                            const WindowShares &held, double reading = -1) override {
        if (failShares) {
            WindowShares failed = held;
            failed.failed = true;
            return failed;
        }
        if (held.generation != generation)
            return held;
        // The SQLite store's rule: a value only grows (unless the plan's
        // reading fell below what is stored), and a window that starts
        // earlier than the stored one is a stale writer's.
        WindowShares &stored = shares[keyOf(provider, account, window)];
        const bool same = stored.start != 0 && std::llabs(stored.start - held.start) <= 2LL * 3600 * 1000;
        if (stored.start > held.start && !same)
            return held;
        if (!same)
            stored = {held.start, {}, false};
        else if (replacesStored(stored, held, reading))
            stored.projects.clear();
        const std::map<std::string, double> percents = roomedPercents(stored, held, reading);
        for (const auto &[project, heldShare] : held.projects) {
            ProjectShare &share = stored.projects[project];
            share.percent = std::max(share.percent, percents.at(project));
            for (const auto &[family, units] : heldShare.counted) {
                double &counted = share.counted[family];
                counted = std::max(counted, units);
            }
        }
        return stored;
    }
};

// Remembers which alerts it has seen, by exact key.
class FakeNotificationLog : public NotificationLog {
  public:
    bool firstTime(const Alert &alert) override {
        const QString key = QStringLiteral("%1|%2|%3|%4|%5")
                                .arg(toQt(alert.provider), toQt(alert.project), toQt(alert.window))
                                .arg(alert.resetsAt)
                                .arg(alert.level);
        if (seen.contains(key))
            return false;
        seen.insert(key);
        return true;
    }
    QSet<QString> seen;
};

// The scan bookkeeping in memory; commits keeps every batch it was given.
class FakeScanLedger : public ScanLedger {
  public:
    std::map<std::string, std::int64_t> read;
    std::map<std::string, std::string> folders;
    QVector<ScanBatch> commits;

    [[nodiscard]] std::int64_t offset(const std::string &path) const override {
        const auto found = read.find(path);
        return found != read.end() ? found->second : 0;
    }
    [[nodiscard]] std::map<std::string, std::int64_t> offsets() const override { return read; }
    [[nodiscard]] std::map<std::string, std::string> projectFolders(const std::string & /*provider*/) const override {
        return folders;
    }
    int commit(const ScanBatch &batch) override {
        commits.append(batch);
        read.insert_or_assign(batch.path, batch.offset);
        for (const ProjectLink &link : batch.projects)
            folders.insert_or_assign(link.folder, link.path);
        return static_cast<int>(batch.messages.size());
    }
};

// Budgets held in memory; failure makes both directions fail with its text.
class FakeBudgetStore : public BudgetStore {
  public:
    Budgets stored;
    QString failure;
    int saves = 0;

    Outcome load(Budgets &budgets) const override {
        if (!failure.isEmpty())
            return Outcome::failure(toStd(failure));
        budgets = stored;
        return {};
    }
    Outcome save(const Budgets &budgets) override {
        if (!failure.isEmpty())
            return Outcome::failure(toStd(failure));
        stored = budgets;
        ++saves;
        return {};
    }
};

// Accounts the test names, and which one is running.
class FakeAccounts : public AccountSource {
  public:
    Accounts known{{{"main", "Main", "/home/main", "Max", true}}, "main"};
    QString current = "main";
    QString commandLine = "main";
    QHash<QString, QVector<SessionSpan>> spans;
    std::int64_t parkedAt = 0;

    [[nodiscard]] Accounts accounts() const override { return known; }
    [[nodiscard]] std::string currentAccount() const override { return toStd(current); }
    [[nodiscard]] std::string commandLineAccount() const override { return toStd(commandLine); }
    [[nodiscard]] std::int64_t primaryParkedAt() const override { return parkedAt; }
    [[nodiscard]] std::map<std::string, std::vector<SessionSpan>> sessionSpans() const override {
        std::map<std::string, std::vector<SessionSpan>> found;
        for (auto it = spans.begin(); it != spans.end(); ++it)
            found[toStd(it.key())].assign(it.value().begin(), it.value().end());
        return found;
    }
};

// A polled source with the readings, change time and schedule the test gives it.
class FakePlanSource : public PlanSource {
  public:
    QVector<Reading> held;
    std::int64_t changed = 0;
    QHash<QString, std::int64_t> resets;
    mutable QString askedFor;  // the primary account the last poll named

    [[nodiscard]] std::vector<Reading> readings(const std::string &primary) const override {
        askedFor = toQt(primary);
        return {held.begin(), held.end()};
    }
    [[nodiscard]] std::int64_t changedAt() const override { return changed; }
    [[nodiscard]] std::map<std::string, std::int64_t> scheduleResets() const override {
        std::map<std::string, std::int64_t> found;
        for (auto it = resets.begin(); it != resets.end(); ++it)
            found.emplace(toStd(it.key()), it.value());
        return found;
    }
};

// A usage source that counts the calls it gets and hands over the batches the
// test gave it (each once, as a real source hands over what is new).
class FakeUsageSource : public UsageSource {
  public:
    int scans = 0;
    QStringList units;
    QVector<ScanBatch> pending;
    UsageCursor seen;  // the cursor the last call was given

    ScanResult scanAll(UsageCursor &cursor, const BatchSink &sink, const ScanProgress &progress = {}) override {
        ++scans;
        seen = cursor;
        if (progress)
            progress(1, 2);
        ScanResult result{1, 10, 0};
        for (const ScanBatch &batch : std::as_const(pending)) {
            result.messages += sink(batch);
            cursor.positions.insert_or_assign(batch.path, batch.offset);
        }
        pending.clear();
        return result;
    }
    ScanResult scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink &sink) override {
        units.append(toQt(unit));
        seen = cursor;
        ScanResult result;
        for (const ScanBatch &batch : std::as_const(pending))
            result.messages += sink(batch);
        pending.clear();
        return result;
    }
};

// Every directory is its own project, unless the test maps it elsewhere.
class FakeProjects : public ProjectResolver {
  public:
    QHash<QString, QString> mapped;
    [[nodiscard]] std::string canonical(const std::string &directory) const override {
        return toStd(mapped.value(toQt(directory), toQt(directory)));
    }
};

// Folders the test calls worktree workspaces, and the repositories it says
// folders are checkouts of.
class FakeWorkspaces : public WorkspaceProbe {
  public:
    QSet<QString> workspaces;
    QHash<QString, QString> repositories;  // a checkout's root, and its origin's name ("" for none)
    QSet<QString> failing;                 // folders git can't be asked about
    QSet<QString> holders;                 // folders that projects are kept in
    mutable int asked = 0;                 // how many times a repository was looked up
    [[nodiscard]] bool holdsCheckouts(const std::string &directory) const override {
        return workspaces.contains(toQt(directory));
    }
    [[nodiscard]] std::optional<bool> holdsProjects(const std::string &directory) const override {
        if (failing.contains(toQt(directory)))
            return std::nullopt;
        return holders.contains(toQt(directory));
    }
    // The nearest root that holds the folder, as git's --show-toplevel finds.
    [[nodiscard]] Repository repository(const std::string &directory) const override {
        ++asked;
        if (failing.contains(toQt(directory)))
            return {{}, {}, true};
        for (QString dir = toQt(directory); !dir.isEmpty(); dir = dir.left(dir.lastIndexOf('/')))
            if (repositories.contains(dir))
                return {toStd(dir), toStd(repositories.value(dir)), false};
        return {};
    }
};

// Project keys held in memory; unkeyed lists the paths the test says usage was recorded under.
class FakeProjectKeys : public ProjectKeyStore {
  public:
    std::map<std::string, std::string> keys;
    std::vector<std::string> recorded;
    int added = 0;                              // how many times keys were added
    bool failing = false;                       // adding fails
    std::map<std::string, std::string> racing;  // keys another process stores first
    [[nodiscard]] std::map<std::string, std::string> projectKeys() const override { return keys; }
    [[nodiscard]] std::vector<std::string> unkeyedProjects() const override {
        std::vector<std::string> found;
        for (const std::string &path : recorded)
            if (keys.count(path) == 0)
                found.push_back(path);
        return found;
    }
    [[nodiscard]] bool addProjectKeys(const std::map<std::string, std::string> &given) override {
        ++added;
        if (failing)
            return false;
        for (const auto &entry : racing)
            keys.insert(entry);
        for (const auto &entry : given)
            keys.insert(entry);
        return true;
    }
    bool repaired = false;
    [[nodiscard]] bool projectKeysRepaired() const override { return repaired; }
    [[nodiscard]] bool repairProjectKeys(const std::map<std::string, std::string> &given) override {
        if (failing)
            return false;
        for (const auto &[path, key] : given)
            keys.insert_or_assign(path, key);
        repaired = true;
        return true;
    }
};

// An agent that is connected or not, as the test says; calls records them.
class FakeIntegration : public Integration {
  public:
    SetupStatus current;
    QString failure;
    QStringList calls;
    SessionEvent event;  // what every payload parses to

    [[nodiscard]] SetupStatus status() const override { return current; }
    SetupResult connect(const SetupRequest &request) override {
        calls << "connect " + toQt(request.binary) + (request.replaceExisting ? " replace" : "");
        if (!failure.isEmpty())
            return {toStd(failure), {}};
        current = connected();
        return {{}, {"connected"}};
    }
    SetupResult disconnect() override {
        calls << "disconnect";
        current = {};
        return {{}, {"disconnected"}};
    }
    [[nodiscard]] SessionEvent sessionEvent(const std::string & /*payload*/) const override { return event; }
    [[nodiscard]] std::string hookReply(const std::string & /*payload*/, const HookVerdict &verdict) override {
        return verdict.blocked.empty() ? verdict.nearing : verdict.blocked;
    }

    static SetupStatus connected() { return {{{"tools", "Tools", "on", true, false, {}}}}; }
};

// A provider with windows of its own that no real one has: a weekly one and
// a daily one, under ids that are not Claude's. Everything a service needs
// of a provider comes from here, so a test of a service says nothing of any
// real agent.
class FakeProvider : public Provider {
  public:
    ProviderInfo declared;
    FakeAccounts account;
    FakePlanSource planSource;
    FakeUsageSource source;
    FakeIntegration setup;
    FakeProjects resolver;

    FakeProvider() {
        declared.id = "fake";
        declared.name = "Fake Agent";
        declared.planName = "Fake plan";
        declared.prices.fallback = 1;
        WindowSpec week;
        week.id = "fake.week";
        week.label = "week";
        week.shortLabel = "wk";
        week.limitName = "weekly";
        week.budgetName = "Weekly limit";
        week.length = 7LL * 24 * 3600 * 1000;
        week.primary = true;
        WindowSpec day;
        day.id = "fake.day";
        day.label = "day";
        day.shortLabel = "d";
        day.limitName = "daily";
        day.budgetName = "Daily limit";
        day.length = 24LL * 3600 * 1000;
        declared.windows = {week, day};
    }

    [[nodiscard]] const ProviderInfo &info() const override { return declared; }
    [[nodiscard]] const AccountSource &accounts() const override { return account; }
    [[nodiscard]] const PlanSource &plan() const override { return planSource; }
    UsageSource &usage() override { return source; }
    Integration &integration() override { return setup; }
    [[nodiscard]] const ProjectResolver &projects() const override { return resolver; }
};

// A hub store in memory; `failing` makes every ingest fail. Like the real
// one, it keeps a response once per (provider, id) and a reading once per
// (provider, machine, account, ts, source, window), and says how many were new.
class FakeHubStore : public HubStore {
  public:
    bool failing = false;
    std::vector<IngestBatch> batches;
    std::vector<Reading> latest;
    std::map<std::string, std::string> aliases;
    std::vector<SessionAccount> sessions;

    [[nodiscard]] std::optional<IngestWritten> ingest(const IngestBatch &batch, std::int64_t /*at*/) override {
        if (failing)
            return std::nullopt;
        batches.push_back(batch);
        IngestWritten written;
        for (const PushedMessage &m : batch.messages)
            if (messageKeys.emplace(m.provider, m.message.id).second)
                ++written.messages;
        for (const Reading &r : batch.readings)
            if (readingKeys.emplace(r.provider, batch.machine, r.account, r.ts, r.source, r.window).second)
                ++written.readings;
        for (const LimitEvent &l : batch.limits)
            if (limitKeys.emplace(l.provider, batch.machine, l.account, l.ts, l.session).second)
                ++written.limits;
        return written;
    }
    [[nodiscard]] std::vector<LimitEvent> latestLimits(const std::string &provider) const override {
        std::vector<LimitEvent> found;
        std::copy_if(hits.begin(), hits.end(), std::back_inserter(found),
                     [&provider](const LimitEvent &l) { return l.provider == provider; });
        return found;
    }
    [[nodiscard]] bool hasUsageOf(const LimitEvent &limit, const std::string &machine) const override {
        return std::any_of(batches.begin(), batches.end(), [&limit, &machine](const IngestBatch &b) {
            return b.machine == machine
                   && std::any_of(b.messages.begin(), b.messages.end(), [&limit](const PushedMessage &m) {
                          return m.provider == limit.provider && m.account == limit.account;
                      });
        });
    }
    [[nodiscard]] std::vector<TokenUse> tokenUse(const std::string & /*provider*/,
                                                 std::int64_t /*now*/) const override {
        return uses;
    }
    [[nodiscard]] std::vector<LimitEvent> limits(const std::string &provider) const override {
        return latestLimits(provider);
    }
    [[nodiscard]] std::map<std::string, TokenCap> tokenCaps(const std::string & /*provider*/) const override {
        return caps;
    }
    std::vector<LimitEvent> hits;
    std::map<std::string, TokenCap> caps;
    std::vector<TokenUse> uses;
    std::set<std::tuple<std::string, std::string, std::string, std::int64_t, std::string>> limitKeys;
    [[nodiscard]] std::vector<Reading> latestReadings() const override {
        ++readingReads;
        return latest;
    }
    // How often each was read whole.
    mutable int readingReads = 0;
    mutable int sessionReads = 0;
    mutable int aliasReads = 0;
    [[nodiscard]] std::vector<SessionAccount> sessionAccounts(const std::string &provider) const override {
        ++sessionReads;
        std::vector<SessionAccount> found;
        std::copy_if(sessions.begin(), sessions.end(), std::back_inserter(found),
                     [&provider](const SessionAccount &s) { return s.provider == provider; });
        return found;
    }
    [[nodiscard]] std::map<std::string, std::string> accountAliases() const override {
        ++aliasReads;
        return aliases;
    }
    [[nodiscard]] std::int64_t freshFor() const override { return fresh; }
    [[nodiscard]] std::map<std::string, std::int64_t> machines() const override { return pushed; }
    [[nodiscard]] bool usable() const override { return !unusable; }
    bool unusable = false;
    std::int64_t fresh = 0;
    std::map<std::string, std::int64_t> pushed;
    // The keys of what is stored, as the real store keys its rows.
    std::set<std::pair<std::string, std::string>> messageKeys;
    std::set<std::tuple<std::string, std::string, std::string, std::int64_t, std::string, std::string>> readingKeys;
};

// Rows waiting to be pushed, numbered from 1, and the cursor over them.
class FakeOutbox : public PushOutbox {
  public:
    std::vector<Message> messages;
    std::vector<Reading> readings;
    PushCursor cursor;
    bool cursorFails = false;
    std::vector<std::string> *calls = nullptr;  // each call, in order, when set

    [[nodiscard]] Outgoing pending(const std::string & /*provider*/, const PushCursor &after,
                                   int limit) const override {
        note("pending");
        Outgoing rows;
        for (auto i = static_cast<std::size_t>(after.messages);
             i < messages.size() && rows.messages.size() < static_cast<std::size_t>(limit); ++i)
            rows.messages.emplace_back(static_cast<std::int64_t>(i + 1), messages[i]);
        for (auto i = static_cast<std::size_t>(after.readings);
             i < readings.size() && rows.readings.size() < static_cast<std::size_t>(limit); ++i)
            rows.readings.emplace_back(static_cast<std::int64_t>(i + 1), readings[i]);
        return rows;
    }
    [[nodiscard]] PushCursor pushCursor(const std::string & /*provider*/) const override {
        note("cursor");
        return cursor;
    }
    [[nodiscard]] bool setPushCursor(const std::string & /*provider*/, const PushCursor &next) override {
        note("set");
        if (cursorFails)
            return false;
        cursor = next;
        return true;
    }

  private:
    void note(const char *call) const {
        if (calls)
            calls->emplace_back(call);
    }
};

// A lock per provider within this process; `refused` makes it never let one
// be taken. Taking and letting go go into `calls` when it is set.
class FakePushLock : public PushLock {
  public:
    bool refused = false;
    std::set<std::string> held;
    std::vector<std::string> *calls = nullptr;

    [[nodiscard]] bool lock(const std::string &provider) override {
        if (refused || !held.insert(provider).second)
            return false;
        if (calls)
            calls->emplace_back("lock");
        return true;
    }
    void unlock(const std::string &provider) override {
        held.erase(provider);
        if (calls)
            calls->emplace_back("unlock");
    }
};

// Remembers cursors; `broken` makes it refuse to.
class FakeCursorStore : public CursorStore {
  public:
    bool broken = false;
    std::map<std::string, UsageCursor> cursors;
    [[nodiscard]] UsageCursor cursor(const std::string &provider) const override {
        const auto found = cursors.find(provider);
        return found == cursors.end() ? UsageCursor() : found->second;
    }
    [[nodiscard]] bool setCursor(const std::string &provider, const UsageCursor &cursor) override {
        if (!broken)
            cursors.insert_or_assign(provider, cursor);
        return !broken;
    }
};

// A disk that fails after some text.
class FailingDisk : public std::streambuf {
  public:
    FailingDisk(const FailingDisk &) = delete;
    FailingDisk &operator=(const FailingDisk &) = delete;
    FailingDisk(FailingDisk &&) = delete;
    FailingDisk &operator=(FailingDisk &&) = delete;
    ~FailingDisk() override = default;
    explicit FailingDisk(std::string text) : m_text(std::move(text)) {
        setg(m_text.data(), m_text.data(), std::next(m_text.data(), static_cast<std::ptrdiff_t>(m_text.size())));
    }

  protected:
    int_type underflow() override { throw std::runtime_error("the disk failed"); }

  private:
    std::string m_text;
};

// Hands over one batch whose `ends` don't go with its messages.
class MismatchedSource : public UsageSource {
  public:
    ScanResult scanAll(UsageCursor & /*cursor*/, const BatchSink &sink, const ScanProgress & /*progress*/) override {
        ScanBatch batch;
        batch.messages.resize(2);
        batch.ends = {1};
        static_cast<void>(sink(batch));
        return {};
    }
    ScanResult scanUnit(const std::string & /*unit*/, UsageCursor &cursor, const BatchSink &sink) override {
        return scanAll(cursor, sink, {});
    }
};

// A hub that keeps what it is sent, or refuses everything while `down`.
class FakeHubClient : public HubClient {
  public:
    bool down = false;
    std::size_t most = SIZE_MAX;  // goes down once it has taken this many
    std::vector<IngestBatch> sent;
    Outcome send(const IngestBatch &batch) override {
        if (down || sent.size() >= most)
            return Outcome::failure("down");
        sent.push_back(batch);
        return {};
    }
};

// A hub to read the fleet from: answers with what the test set, or as `kind`.
class FakeFleetSource : public FleetSource {
  public:
    FleetFetch::Kind kind = FleetFetch::Kind::Ok;
    std::string error = "down";
    std::string poolsPayload = "{}";
    std::vector<FleetPoolRef> poolRefs;
    std::map<std::pair<std::string, std::string>, std::string> statuses;
    int poolsAsked = 0;
    int statusAsked = 0;
    [[nodiscard]] int asked() const { return poolsAsked + statusAsked; }
    FleetFetch pools() override {
        ++poolsAsked;
        if (kind != FleetFetch::Kind::Ok)
            return {kind, {}, {}, error};
        return {kind, poolsPayload, poolRefs, {}};
    }
    FleetFetch status(const std::string &provider, const std::string &account) override {
        ++statusAsked;
        const auto found = statuses.find({provider, account});
        if (kind != FleetFetch::Kind::Ok)
            return {kind, {}, {}, error};
        if (found == statuses.end())
            return {FleetFetch::Kind::Refused, {}, {}, "no such account"};
        return {kind, found->second, {}, {}};
    }
};

// A hub for the headless allot: the fleet as FakeFleetSource answers it,
// and whether it is well.
class FakeHubReader : public HubReader {
  public:
    FakeFleetSource fleet;
    FleetFetch::Kind healthKind = FleetFetch::Kind::Ok;
    FleetFetch health() override {
        if (healthKind != FleetFetch::Kind::Ok)
            return {healthKind, {}, {}, "down"};
        return {healthKind, "{\"ok\":true}", {}, {}};
    }
    FleetFetch pools() override { return fleet.pools(); }
    FleetFetch status(const std::string &provider, const std::string &account) override {
        return fleet.status(provider, account);
    }
};

// The fleet's last answers, in memory.
class FakeFleetCache : public FleetCache {
  public:
    std::optional<FleetCached> pools;
    std::map<std::pair<std::string, std::string>, FleetCached> statuses;
    [[nodiscard]] std::optional<FleetCached> loadPools() const override { return pools; }
    [[nodiscard]] bool savePools(const FleetCached &read) override {
        pools = read;
        return true;
    }
    [[nodiscard]] std::optional<FleetCached> loadStatus(const std::string &provider,
                                                        const std::string &account) const override {
        const auto found = statuses.find({provider, account});
        return found == statuses.end() ? std::nullopt : std::optional<FleetCached>(found->second);
    }
    [[nodiscard]] bool saveStatus(const std::string &provider, const std::string &account,
                                  const FleetCached &read) override {
        statuses[{provider, account}] = read;
        return true;
    }
};
