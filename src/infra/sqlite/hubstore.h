#pragma once

#include "domain/hub_store.h"

#include <QString>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

class SqliteStore;

// The hub's storage, in the same database (and schema) as a desktop's, on
// the connection of the SqliteStore it is given. It also keeps the hub's
// access keys, by the hash of each (never the key itself).
class SqliteHub : public HubStore {
  public:
    explicit SqliteHub(SqliteStore &store) : m_store(store) {}

    [[nodiscard]] bool ingest(const IngestBatch &batch, std::int64_t at) override;
    [[nodiscard]] std::vector<Reading> latestReadings() const override;
    [[nodiscard]] std::vector<SessionAccount> sessionAccounts(const std::string &provider) const override;
    [[nodiscard]] std::map<std::string, std::string> accountAliases() const override;
    [[nodiscard]] std::int64_t freshFor() const override;
    [[nodiscard]] std::map<std::string, std::int64_t> machines() const override;

    // Sets how long a reading stays fresh, in ms; 0 goes back to the default.
    [[nodiscard]] bool setFreshFor(std::int64_t ms);

    // The policy for callers with a certificate, as it was imported; empty
    // when none was.
    [[nodiscard]] QString policy() const;
    [[nodiscard]] bool setPolicy(const QString &text);

    // Renames an account across the fleet; an empty name removes the rename.
    [[nodiscard]] bool setAccountAlias(const std::string &account, const std::string &name);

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
    SqliteStore &m_store;
};
