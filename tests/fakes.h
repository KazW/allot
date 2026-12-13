#pragma once

// Test doubles for the ports in src/domain/: each is the smallest working
// stand-in, so a service can be tested without files, a database, processes
// or the clock. Where a port has a real adapter (the SQLite store, the
// budgets file), the adapter's own tests hold it to the same behavior.

#include "qtstd.h"
#include "domain/account_source.h"
#include "domain/backup_store.h"
#include "domain/calendar.h"
#include "domain/daemon_probe.h"
#include "domain/integration.h"
#include "domain/plan_source.h"
#include "domain/provider.h"
#include "domain/budget_store.h"
#include "domain/clock.h"
#include "domain/fit_cache.h"
#include "domain/notification_log.h"
#include "domain/notifier.h"
#include "domain/project_resolver.h"
#include "domain/scan_ledger.h"
#include "domain/usage_source.h"
#include "domain/usage_store.h"
#include "domain/workspace_probe.h"

#include <QHash>
#include <QSet>
#include <QVector>
#include <algorithm>
#include <cstdint>
#include <map>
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

    [[nodiscard]] std::vector<Message> messages(const std::string & /*provider*/, std::int64_t since) const override {
        std::vector<Message> found;
        for (const Message &m : responses)
            if (m.ts >= since)
                found.push_back(m);
        std::sort(found.begin(), found.end(), [](const Message &a, const Message &b) { return a.ts < b.ts; });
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
        // The SQLite store's rule: a value only grows, and a window that
        // starts earlier than the stored one is a stale writer's.
        WindowShares &stored = shares[keyOf(provider, account, window)];
        const bool same = stored.start != 0 && std::llabs(stored.start - held.start) <= 2LL * 3600 * 1000;
        if (stored.start > held.start && !same)
            return held;
        if (!same)
            stored = {held.start, {}, false};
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

    [[nodiscard]] Accounts accounts() const override { return known; }
    [[nodiscard]] std::string currentAccount() const override { return toStd(current); }
    [[nodiscard]] std::string commandLineAccount() const override { return toStd(commandLine); }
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
    ScanResult scanUnit(const std::string &unit, UsageCursor &cursor, const BatchSink & /*sink*/) override {
        units.append(toQt(unit));
        seen = cursor;
        return {};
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

// Folders the test calls worktree workspaces.
class FakeWorkspaces : public WorkspaceProbe {
  public:
    QSet<QString> workspaces;
    [[nodiscard]] bool holdsCheckouts(const std::string &directory) const override {
        return workspaces.contains(toQt(directory));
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

// Local days that lie `offset` ms from UTC's, as a time zone far from Greenwich would have them.
class FakeCalendar : public Calendar {
  public:
    explicit FakeCalendar(std::int64_t offset = 0) : m_offset(offset) {}
    [[nodiscard]] std::int64_t dayOf(std::int64_t ms) const override {
        const std::int64_t local = ms + m_offset;
        const std::int64_t day = 24LL * 3600 * 1000;
        return (local >= 0 ? local : local - (day - 1)) / day;
    }

  private:
    std::int64_t m_offset;
};

class FakeDaemonProbe : public DaemonProbe {
  public:
    bool active = false;
    [[nodiscard]] bool running() const override { return active; }
};

// A backup folder in memory that logs what was asked of it, in order.
class FakeBackupStore : public BackupStore {
  public:
    std::vector<BackupEntry> entries;
    std::vector<std::string> log;  // "create", "remove:NAME", "restore:FILE", in the order they came
    bool hasDatabase = true;
    std::string createError;  // a backup fails with this when set
    std::string removeError;
    std::string restoreError;
    int made = 0;                // how many copies were made, for their names
    FakeClock *clock = nullptr;  // when set, a backup takes `takes` ms of it
    std::int64_t takes = 0;

    [[nodiscard]] bool databaseExists() const override { return hasDatabase; }

    [[nodiscard]] BackupMade create(BackupKind kind, int version, std::int64_t at) override {
        log.emplace_back("create");
        if (clock)
            clock->set(clock->now() + takes);
        if (!createError.empty())
            return {Outcome::failure(createError), {}, {}};
        BackupEntry entry;
        entry.name = "backup-" + std::to_string(++made);
        entry.kind = kind;
        entry.version = version;
        entry.at = at;
        entries.push_back(entry);
        return {{}, entry, {}};
    }

    [[nodiscard]] std::vector<BackupEntry> list() const override { return entries; }

    [[nodiscard]] Outcome remove(const BackupEntry &entry) override {
        log.push_back("remove:" + entry.name);
        if (!removeError.empty())
            return Outcome::failure(removeError);
        entries.erase(std::remove_if(entries.begin(), entries.end(),
                                     [&entry](const BackupEntry &each) { return each.name == entry.name; }),
                      entries.end());
        return {};
    }

    [[nodiscard]] Outcome restore(const std::string &file) override {
        log.push_back("restore:" + file);
        return restoreError.empty() ? Outcome{} : Outcome::failure(restoreError);
    }

    // A copy that was already in the folder, taken at `at`.
    void add(const std::string &name, BackupKind kind, std::int64_t at, int version = 0) {
        BackupEntry entry;
        entry.name = name;
        entry.kind = kind;
        entry.at = at;
        entry.version = version;
        entries.push_back(entry);
    }

    [[nodiscard]] std::vector<std::string> names() const {
        std::vector<std::string> found;
        found.reserve(entries.size());
        for (const BackupEntry &entry : entries)
            found.push_back(entry.name);
        std::sort(found.begin(), found.end());
        return found;
    }
};
