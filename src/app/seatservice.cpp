#include "app/seatservice.h"

#include "domain/contract.h"

#include <cstdint>
#include <string>
#include <vector>

void SeatService::observe() {
    const std::string provider = m_provider.info().id;
    const Accounts known = m_provider.accounts().accounts();
    // Without a switcher that seats, there is nothing to follow.
    if (!known.seating())
        return;
    const std::string seated = known.seated();
    const std::string primary = known.primary();
    ALLOT_EXPECT(!seated.empty());
    ALLOT_EXPECT(!primary.empty());
    std::vector<SeatChange> history = m_store.seatChanges(provider);
    bool recorded = false;
    if (history.empty()) {
        m_store.recordSeat({0, primary, provider});
        const std::int64_t parked = m_provider.accounts().primaryParkedAt();
        if (seated != primary && parked > 0)
            m_store.recordSeat({parked, seated, provider});
        history = m_store.seatChanges(provider);
        recorded = true;
        // The store may have refused the write (another process held it):
        // nothing to compare with, so look again at the next call.
        if (history.empty())
            return;
    }
    // Another process may have moved the seat since the registry was read;
    // a stale reading must not be written over its newer one.
    if (history.back().account != seated && m_provider.accounts().accounts().seated() == seated) {
        m_store.recordSeat({m_clock.now(), seated, provider});
        recorded = true;
    }
    // Earlier responses may now belong to another account.
    if (recorded)
        static_cast<void>(m_cache.clearShares(provider));
}
