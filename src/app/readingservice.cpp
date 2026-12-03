#include "app/readingservice.h"
#include "qtstd.h"

#include <QtGlobal>

int ReadingService::record(const std::vector<Reading> &readings) {
    int written = 0;
    for (const Reading &given : readings) {
        Reading r = given;
        r.provider = m_provider;
        // Polled sources repeat themselves; only a change (or five minutes)
        // is worth a row. A limit message is a fact, and always counts.
        if (r.source != Sources::LimitHit) {
            if (const auto last = m_store.latestReading(r)) {
                const bool same = qAbs(last->percent - r.percent) < 1e-9 && qAbs(last->resetsAt - r.resetsAt) < 120000;
                if (r.ts <= last->ts || (same && r.ts - last->ts < 5LL * 60 * 1000))
                    continue;
            }
        }
        if (m_store.insertReading(r))
            ++written;
    }
    return written;
}

int ReadingService::import(const PlanSource &source, const QString &primary) {
    return record(source.readings(toStd(primary)));
}
