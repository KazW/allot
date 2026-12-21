#include "app/pushservice.h"

#include "domain/contract.h"

#include <string>
#include <utility>

namespace {
// A provider's push lock, let go of however the push ends.
class Holding {
  public:
    Holding(PushLock &lock, const std::string &provider)
        : m_lock(lock), m_provider(provider), m_taken(lock.lock(provider)) {}
    ~Holding() {
        if (m_taken)
            m_lock.unlock(m_provider);
    }
    Holding(const Holding &) = delete;
    Holding &operator=(const Holding &) = delete;
    Holding(Holding &&) = delete;
    Holding &operator=(Holding &&) = delete;

    [[nodiscard]] bool taken() const { return m_taken; }

  private:
    PushLock &m_lock;
    std::string m_provider;
    bool m_taken;
};
}  // namespace

IngestBatch PushService::batchOf(const Outgoing &rows) const {
    IngestBatch batch;
    batch.machine = m_setup.machine;
    batch.messages.reserve(rows.messages.size());
    // Each response names its account: the hub has no records of its own to
    // work it out from.
    for (const auto &[row, message] : rows.messages) {
        std::string account = message.recordedAccount.value_or("");
        if (!message.recordedAccount && message.session && !message.session->empty())
            account = m_accountOf(*message.session, message.ts);
        batch.messages.push_back({m_setup.provider, message, std::move(account)});
    }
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
    // Held until this returns, past the last move of the cursor.
    const Holding held(m_lock, m_setup.provider);
    if (!held.taken()) {
        report.error = "Another push is already running, or its lock can't be opened";
        return report;
    }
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
