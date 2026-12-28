#pragma once

#include "domain/limit_event.h"
#include "domain/pools.h"
#include "domain/reading.h"
#include "domain/usage.h"
#include "domain/usage_attribution.h"
#include "domain/usage_store.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

// A response one machine recorded, and whose plan it counted against. Each
// names its account, so a session that changes account and back is counted
// right in whatever order its responses arrive.
struct PushedMessage {
    std::string provider;
    Message message;
    std::string account;  // empty when the machine didn't know
    UsageAttribution attribution = {};
};

// What one machine sends the hub in one push: the responses, plan readings
// and limits hit that it recorded since its last acknowledged push.
struct IngestBatch {
    std::string machine;
    std::vector<PushedMessage> messages;
    std::vector<Reading> readings;
    std::vector<LimitEvent> limits;
};

// How much of a push was taken: the rows stored anew, the well-formed rows
// that were already there (a resend, or the same row twice in one push), and
// the rows refused: malformed ones, and limits of accounts the machine pushes no
// usage for.
struct IngestCount {
    int messages = 0;
    int readings = 0;
    int duplicates = 0;
    int refused = 0;
    int limits = 0;
};

// The rows a store actually wrote of a batch; the rest were already there.
struct IngestWritten {
    int messages = 0;
    int readings = 0;
    int limits = 0;
};

// Where the hub keeps every machine's usage. A push can arrive twice (a
// machine resends what wasn't acknowledged), so storing is idempotent.
class HubStore {
  public:
    HubStore() = default;
    HubStore(const HubStore &) = delete;
    HubStore &operator=(const HubStore &) = delete;
    HubStore(HubStore &&) = delete;
    HubStore &operator=(HubStore &&) = delete;
    virtual ~HubStore() = default;
    // Stores a batch whole, with how many of its rows were new, or none of it
    // (nullopt).
    [[nodiscard]] virtual std::optional<IngestWritten> ingest(const IngestBatch &batch, std::int64_t at) = 0;
    // The latest reading of every (provider, account, window) that names its account.
    [[nodiscard]] virtual std::vector<Reading> latestReadings() const = 0;
    // The latest limit each account of the provider hit; more than one of an
    // account when several share its time.
    [[nodiscard]] virtual std::vector<LimitEvent> latestLimits(const std::string &provider) const = 0;
    // Every limit the accounts of the provider hit, oldest first.
    [[nodiscard]] virtual std::vector<LimitEvent> limits(const std::string &provider) const = 0;
    // The caps set for the provider's accounts, by their names in the fleet.
    [[nodiscard]] virtual std::map<std::string, TokenCap> tokenCaps(const std::string &provider) const = 0;
    // Whether the machine has pushed a response of the limit's account.
    [[nodiscard]] virtual bool hasUsageOf(const LimitEvent &limit, const std::string &machine) const = 0;
    // What each account of the provider used in the rolling windows that end
    // at `now` (TokenWindows), and when it last did; every account a response
    // ever named, however long ago.
    [[nodiscard]] virtual std::vector<TokenUse> tokenUse(const std::string &provider, std::int64_t now) const = 0;
    // The account each session ran as, from each response where it changed, as
    // the machines named them; a session's are in time order. A session is one
    // machine's: two machines that name a session alike have one each, keyed
    // as the usage the hub's reports read keys them (see FleetReports::Stores).
    [[nodiscard]] virtual std::vector<SessionAccount> sessionAccounts(const std::string &provider) const = 0;
    // Account renames: an account as a machine names it, to its name in the fleet.
    [[nodiscard]] virtual std::map<std::string, std::string> accountAliases() const = 0;
    // How long a pool's newest reading stays fresh enough to route by, in ms;
    // 0 when it was never set (the service's default applies).
    [[nodiscard]] virtual std::int64_t freshFor() const = 0;
    // The machines that have pushed, with when each last did (ms since epoch).
    [[nodiscard]] virtual std::map<std::string, std::int64_t> machines() const = 0;
    // Whether the store is still where it was opened and answers a read of
    // what the hub keeps: false when its file is gone or replaced (a deleted
    // file, a lost volume), damaged, or without its tables. It only reads, so
    // a disk that is full or read-only still counts as usable.
    [[nodiscard]] virtual bool usable() const = 0;
};
