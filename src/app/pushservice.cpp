#include "app/pushservice.h"

#include "domain/contract.h"

#include <algorithm>
#include <map>
#include <utility>

IngestBatch PushService::batchOf(const Outgoing &rows) const {
    IngestBatch batch;
    batch.machine = m_setup.machine;
    // Each session's account, from the earliest of its responses in the batch:
    // the hub has no records of its own to work it out from.
    std::map<std::pair<std::string, std::string>, std::int64_t> spans;
    for (const auto &[row, message] : rows.messages) {
        batch.messages.push_back({m_setup.provider, message});
        if (!message.session || message.session->empty())
            continue;
        const std::string account = m_accountOf(*message.session, message.ts);
        if (account.empty())
            continue;
        const auto key = std::make_pair(*message.session, account);
        const auto found = spans.find(key);
        if (found == spans.end() || message.ts < found->second)
            spans.insert_or_assign(key, message.ts);
    }
    for (const auto &[key, since] : spans)
        batch.sessions.push_back({key.first, key.second, since, m_setup.provider});
    // A session is spanned once per account, and only by the batch's messages.
    ALLOT_EXPECT(batch.sessions.size() <= rows.messages.size());
    for (const auto &[row, stored] : rows.readings) {
        Reading reading = stored;
        reading.provider = m_setup.provider;
        if (reading.account.empty())
            reading.account = m_accountOf(reading.session, reading.ts);
        batch.readings.push_back(std::move(reading));
    }
    ALLOT_EXPECT(batch.messages.size() == rows.messages.size() && batch.readings.size() == rows.readings.size());
    return batch;
}

PushService::Report PushService::push() {
    Report report;
    PushCursor cursor = m_outbox.pushCursor(m_setup.provider);
    // loop bound: m_setup.maxBatches batches, each of at most batchSize rows of each kind
    while (report.batches < m_setup.maxBatches) {
        const Outgoing rows = m_outbox.pending(m_setup.provider, cursor, m_setup.batchSize);
        if (rows.messages.empty() && rows.readings.empty())
            break;
        if (const Outcome sent = m_hub.send(batchOf(rows)); !sent.ok()) {
            report.error = sent.error;
            break;
        }
        PushCursor next = cursor;
        if (!rows.messages.empty())
            next.messages = rows.messages.back().first;
        if (!rows.readings.empty())
            next.readings = rows.readings.back().first;
        // A cursor only moves forward.
        ALLOT_EXPECT(next.messages >= cursor.messages && next.readings >= cursor.readings);
        if (!m_outbox.setPushCursor(m_setup.provider, next)) {
            report.error = "Pushed, but couldn't record how far: the rows will be sent again";
            break;
        }
        cursor = next;
        report.messages += static_cast<int>(rows.messages.size());
        report.readings += static_cast<int>(rows.readings.size());
        ++report.batches;
    }
    // Nothing is counted as pushed beyond what the batches could carry.
    ALLOT_EXPECT(report.batches <= m_setup.maxBatches && report.messages <= report.batches * m_setup.batchSize
                 && report.readings <= report.batches * m_setup.batchSize);
    return report;
}
