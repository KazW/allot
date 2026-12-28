#pragma once

#include "domain/hub_store.h"
#include "domain/outcome.h"

#include <QString>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

class SqliteStore;

// The hub's storage, in the same database (and schema) as a desktop's, on
// the connection of the SqliteStore it is given. It also keeps the hub's
// access keys, by the hash of each (never the key itself).
//
// It reads the usage back as the hub's reports need it: every session is
// one machine's (SqliteStore::Sessions::ByMachine), in the responses, the
// readings and the accounts each session ran as alike, so what one machine
// pushes about a session can't change whose another machine's responses were.
class SqliteHub : public HubStore, public UsageReader {
  public:
    // Notes which file the store's database is, for usable() to see it is still there.
    explicit SqliteHub(SqliteStore &store);

    [[nodiscard]] std::optional<IngestWritten> ingest(const IngestBatch &batch, std::int64_t at) override;
    [[nodiscard]] std::vector<Reading> latestReadings() const override;
    [[nodiscard]] std::vector<LimitEvent> latestLimits(const std::string &provider) const override;
    [[nodiscard]] std::vector<LimitEvent> limits(const std::string &provider) const override;
    [[nodiscard]] std::map<std::string, TokenCap> tokenCaps(const std::string &provider) const override;
    [[nodiscard]] bool hasUsageOf(const LimitEvent &limit, const std::string &machine) const override;
    [[nodiscard]] std::vector<TokenUse> tokenUse(const std::string &provider, std::int64_t now) const override;
    [[nodiscard]] std::vector<SessionAccount> sessionAccounts(const std::string &provider) const override;

    [[nodiscard]] std::vector<Message> messages(const std::string &provider, std::int64_t since) const override;
    [[nodiscard]] std::vector<Message> messagesOf(const std::string &provider,
                                                  const std::set<std::string> &projects) const override;
    [[nodiscard]] std::vector<ProjectTotal> projectTotals(const std::string &provider) const override;
    [[nodiscard]] std::int64_t lastMessageAt(const std::string &provider, const std::string &session) const override;
    [[nodiscard]] std::int64_t firstMessageAt(const std::string &provider) const override;
    [[nodiscard]] std::vector<Reading> readings(const ReadingQuery &query) const override;
    [[nodiscard]] std::optional<Reading> latestReading(const Reading &series) const override;
    [[nodiscard]] std::vector<SeatChange> seatChanges(const std::string &provider) const override;
    [[nodiscard]] std::map<std::string, std::string> accountAliases() const override;
    [[nodiscard]] std::int64_t freshFor() const override;
    [[nodiscard]] std::map<std::string, std::int64_t> machines() const override;
    [[nodiscard]] bool usable() const override;

    // Sets how long a reading stays fresh, in ms; 0 goes back to the default.
    [[nodiscard]] bool setFreshFor(std::int64_t ms);

    // The policy for callers with a certificate, as it was imported; empty
    // when none was.
    [[nodiscard]] QString policy() const;
    [[nodiscard]] bool setPolicy(const QString &text);

    // The token caps, as they were imported (see parseTokenCaps); empty when none were.
    [[nodiscard]] QString tokenCapsText() const;
    [[nodiscard]] bool setTokenCaps(const QString &text);

    // Renames an account across the fleet; an empty name removes the rename.
    [[nodiscard]] bool setAccountAlias(const std::string &account, const std::string &name);

    // Copies the database to `file` as it is at one moment, while the hub
    // goes on writing (VACUUM INTO, a read like any other in WAL mode). The
    // copy is made in a private directory beside `file`, restricted to the
    // owner and renamed over it, so a backup that fails leaves no file behind
    // and one that is made replaces `file` whole. It refuses to write over the
    // database itself or its -wal, -shm or -journal file.
    [[nodiscard]] Outcome backup(const QString &file) const;
    // Whether `file` is the database or one of the files SQLite keeps beside it.
    [[nodiscard]] bool isDatabase(const QString &file) const;

    struct Key {
        QString name;
        std::int64_t created = 0;
        std::int64_t revoked = 0;  // 0: in use
    };
    // Adds a key by its hash; false when the name or the hash is taken.
    [[nodiscard]] bool addKey(const QString &name, const QString &hash, std::int64_t at);
    [[nodiscard]] bool revokeKey(const QString &name, std::int64_t at);
    [[nodiscard]] std::vector<Key> keys() const;
    // The name of the key in use with this hash, if there is one.
    [[nodiscard]] std::optional<QString> keyNamed(const QString &hash) const;

  private:
    // A file as the system knows it: its device and inode.
    using FileId = std::pair<std::uint64_t, std::uint64_t>;
    [[nodiscard]] static std::optional<FileId> fileId(const QString &path);

    SqliteStore &m_store;
    QString m_path;                // the database file, absolute
    std::optional<FileId> m_file;  // which file it was when opened; none when it is no file
};
