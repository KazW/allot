#pragma once

#include "domain/reading.h"
#include "domain/usage.h"

#include <QString>
#include <QVector>
#include <optional>
#include <cstdint>

// What one project has used over all time.
struct ProjectTotal {
    QString project;
    Tokens tokens;
    std::int64_t lastActive = 0;
};

// A session was seen running as an account from a moment on.
struct SessionAccount {
    QString session;
    QString account;
    std::int64_t since = 0;  // ms since epoch
    QString provider;
};

// Which readings to load: the ones of a window since a time, narrowed by the
// optional fields.
struct ReadingQuery {
    QString provider;
    QString window;
    std::int64_t since = 0;
    QString source;            // only this source; empty: any
    bool withAccount = false;  // only readings that name their account
    bool withReset = false;    // only readings that know when the window resets
    double atLeast = -1;       // only readings at or above this percent
};

// The read side of allot's record of usage: what the transcripts and the
// plan's readings said. The windows and reports only read.
class UsageReader {
  public:
    virtual ~UsageReader() = default;
    // Every response since a time, oldest first. Message::id isn't filled.
    [[nodiscard]] virtual QVector<Message> messages(const QString &provider, std::int64_t since) const = 0;
    [[nodiscard]] virtual QVector<ProjectTotal> projectTotals(const QString &provider) const = 0;
    // When a session last answered; 0 when it never has.
    [[nodiscard]] virtual std::int64_t lastMessageAt(const QString &provider, const QString &session) const = 0;
    // When the first response was made; 0 when there is none.
    [[nodiscard]] virtual std::int64_t firstMessageAt(const QString &provider) const = 0;
    [[nodiscard]] virtual QVector<Reading> readings(const ReadingQuery &query) const = 0;
    // The newest reading of the same window, source, account and session as
    // the one given.
    [[nodiscard]] virtual std::optional<Reading> latestReading(const Reading &series) const = 0;
    [[nodiscard]] virtual QVector<SessionAccount> sessionAccounts(const QString &provider) const = 0;
};

// The write side: what the status line, the hook and the importers record.
class UsageWriter {
  public:
    virtual ~UsageWriter() = default;
    // True when the reading was new.
    virtual bool insertReading(const Reading &reading) = 0;
    virtual void recordSession(const SessionAccount &session) = 0;
};

// Both sides, for code that reads and records.
class UsageStore : public UsageReader, public UsageWriter {};
