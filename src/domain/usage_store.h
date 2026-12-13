#pragma once

#include "domain/reading.h"
#include "domain/usage.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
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
};

// Takes responses one at a time, so a total over weeks of history is folded as
// the responses go by and none is kept: what a visitor holds is as big as the
// number of its projects, models and windows, never the number of responses.
class MessageVisitor {
  public:
    MessageVisitor() = default;
    MessageVisitor(const MessageVisitor &) = delete;
    MessageVisitor &operator=(const MessageVisitor &) = delete;
    MessageVisitor(MessageVisitor &&) = delete;
    MessageVisitor &operator=(MessageVisitor &&) = delete;
    virtual ~MessageVisitor() = default;
    // The message is a page's, and goes with the next page: copy what is
    // needed, never keep the reference.
    virtual void visit(const Message &message) = 0;
};

// How a reader pages through the responses of a provider, oldest first. A
// fresh cursor names the time to start from; the reader that is handed it
// moves it past what it delivered, and only that reader understands the rest.
struct MessageCursor {
    std::int64_t ts = 0;        // the time to start from; then the last response delivered
    std::string id;             // that response's id, which tells responses of one time apart
    std::size_t delivered = 0;  // responses delivered so far
    bool started = false;       // whether `ts` and `id` name a response delivered
    bool snapshot = false;      // whether the reader holds a snapshot open until the empty page
};

// The most responses a page holds.
constexpr std::size_t MessagePageSize = 1000;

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
    // Replaces `page` with the next responses of the provider (at most
    // MessagePageSize, oldest first, responses of one time in no particular
    // order but always the same one) and moves the cursor past them; an empty
    // page means there are no more. A reader holds no more than a page, and
    // may hold one snapshot of the store from the first page to the empty one,
    // so a caller reads to the end: it uses forEachMessage.
    virtual void nextMessages(const std::string &provider, MessageCursor &cursor, std::vector<Message> &page) const = 0;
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

// Shows every response of a provider since a time to the visitor, oldest first,
// a page at a time: the history is never in memory whole.
void forEachMessage(const UsageReader &reader, const std::string &provider, std::int64_t since,
                    MessageVisitor &visitor);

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
