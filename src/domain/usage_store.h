#pragma once

#include "domain/reading.h"
#include "domain/usage.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

// What one project has used over all time.
struct ProjectTotal {
    std::string project;
    Tokens tokens;
    std::int64_t lastActive = 0;
};

// A session was seen running as an account from a moment on.
struct SessionAccount {
    std::string session;
    std::string account;
    std::int64_t since = 0;  // ms since epoch
    std::string provider;
};

// An account was seated (its login put in the shared home that every session
// starts in) from a moment on.
struct SeatChange {
    std::int64_t since = 0;  // ms since epoch
    std::string account;
    std::string provider;
};

// What to add to the seat history, given what it holds now.
using SeatObserver = std::function<std::vector<SeatChange>(const std::vector<SeatChange> &history)>;

// Which readings to load: the ones of a window since a time, narrowed by the
// optional fields.
struct ReadingQuery {
    std::string provider;
    std::string window;
    std::int64_t since = 0;
    std::string source;        // only this source; empty: any
    bool withAccount = false;  // only readings that name their account
    bool withReset = false;    // only readings that know when the window resets
    double atLeast = -1;       // only readings at or above this percent
    bool newest = false;       // of those, only each account's newest (all that share its time)
};

// The read side of allot's record of usage: what the transcripts and the
// plan's readings said. The windows and reports only read.
class UsageReader {
  public:
    UsageReader() = default;
    UsageReader(const UsageReader &) = delete;
    UsageReader &operator=(const UsageReader &) = delete;
    UsageReader(UsageReader &&) = delete;
    UsageReader &operator=(UsageReader &&) = delete;
    virtual ~UsageReader() = default;
    // Every response since a time, oldest first. Message::id isn't filled.
    [[nodiscard]] virtual std::vector<Message> messages(const std::string &provider, std::int64_t since) const = 0;
    // Every response counted under one of these projects, whenever it was made, oldest first.
    [[nodiscard]] virtual std::vector<Message> messagesOf(const std::string &provider,
                                                          const std::set<std::string> &projects) const = 0;
    [[nodiscard]] virtual std::vector<ProjectTotal> projectTotals(const std::string &provider) const = 0;
    // When a session last answered; 0 when it never has.
    [[nodiscard]] virtual std::int64_t lastMessageAt(const std::string &provider, const std::string &session) const = 0;
    // When the first response was made; 0 when there is none.
    [[nodiscard]] virtual std::int64_t firstMessageAt(const std::string &provider) const = 0;
    [[nodiscard]] virtual std::vector<Reading> readings(const ReadingQuery &query) const = 0;
    // The newest reading of the same window, source, account and session as
    // the one given.
    [[nodiscard]] virtual std::optional<Reading> latestReading(const Reading &series) const = 0;
    [[nodiscard]] virtual std::vector<SessionAccount> sessionAccounts(const std::string &provider) const = 0;
    // Who was seated since when, oldest first.
    [[nodiscard]] virtual std::vector<SeatChange> seatChanges(const std::string &provider) const = 0;
};

// The write side: what the status line, the hook and the importers record.
class UsageWriter {
  public:
    UsageWriter() = default;
    UsageWriter(const UsageWriter &) = delete;
    UsageWriter &operator=(const UsageWriter &) = delete;
    UsageWriter(UsageWriter &&) = delete;
    UsageWriter &operator=(UsageWriter &&) = delete;
    virtual ~UsageWriter() = default;
    // True when the reading was new.
    [[nodiscard]] virtual bool insertReading(const Reading &reading) = 0;
    virtual void recordSession(const SessionAccount &session) = 0;
    // Looks at the seat with the history locked against every other writer,
    // so an observation made before another process's can't be written after
    // it: the observer reads the registry once the lock is held, and what it
    // returns is added. True when something was; false when there was
    // nothing to add or the store couldn't take the lock or write (the
    // caller looks again next time).
    [[nodiscard]] virtual bool observeSeat(const std::string &provider, const SeatObserver &observer) = 0;
};

// Both sides, for code that reads and records.
class UsageStore : public UsageReader, public UsageWriter {};
