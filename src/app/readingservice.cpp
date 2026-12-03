#include "app/readingservice.h"

#include "domain/contract.h"

#include <cmath>
#include <cstddef>

int ReadingService::record(const std::vector<Reading> &readings) {
    // A reading is stored as its provider's, and found by that name.
    ALLOT_EXPECT(!m_provider.empty());
    int written = 0;
    for (const Reading &given : readings) {
        Reading r = given;
        // A reading with numbers that can't be real is dropped: it would only
        // mislead the calibration.
        if (!r.plausible())
            continue;
        r.provider = m_provider;
        // Polled sources repeat themselves; only a change (or five minutes)
        // is worth a row. A limit message is a fact, and always counts.
        if (r.source != Sources::LimitHit) {
            if (const auto last = m_store.latestReading(r)) {
                const bool same =
                    std::abs(last->percent - r.percent) < 1e-9 && std::llabs(last->resetsAt - r.resetsAt) < 120000;
                if (r.ts <= last->ts || (same && r.ts - last->ts < 5LL * 60 * 1000))
                    continue;
            }
        }
        if (m_store.insertReading(r))
            ++written;
    }
    // Readings are only ever stored or left out.
    ALLOT_EXPECT(written >= 0 && static_cast<std::size_t>(written) <= readings.size());
    return written;
}

int ReadingService::import(const PlanSource &source, const std::string &primary) {
    return record(source.readings(primary));
}
