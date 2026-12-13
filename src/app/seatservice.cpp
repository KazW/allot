#include "app/seatservice.h"

#include "domain/contract.h"

#include <cstdint>
#include <string>
#include <vector>

void SeatService::observe() {
    const std::string provider = m_provider.info().id;
    // The registry is read inside the store's lock (the observer runs once it
    // is held), so a reading made before another process's can't be written
    // after it.
    const bool recorded = m_store.observeSeat(provider, [&](const std::vector<SeatChange> &history) {
        std::vector<SeatChange> added;
        const Accounts known = m_provider.accounts().accounts();
        // Without a switcher that seats, there is nothing to follow.
        if (!known.seating())
            return added;
        const std::string seated = known.seated();
        const std::string primary = known.primary();
        ALLOT_EXPECT(!seated.empty());
        ALLOT_EXPECT(!primary.empty());
        std::string last = history.empty() ? std::string() : history.back().account;
        if (history.empty()) {
            // The primary sat there from the start, until its login first moved out.
            added.push_back({0, primary, provider});
            last = primary;
            const std::int64_t parked = m_provider.accounts().primaryParkedAt();
            if (seated != primary && parked > 0) {
                added.push_back({parked, seated, provider});
                last = seated;
            }
        }
        if (last != seated)
            added.push_back({m_clock.now(), seated, provider});
        return added;
    });
    // Earlier responses may now belong to another account.
    if (recorded)
        static_cast<void>(m_cache.clearShares(provider));
}
