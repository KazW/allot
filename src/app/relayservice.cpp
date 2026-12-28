#include "app/relayservice.h"

#include "domain/contract.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {
// Where each response's last line is in a batch, in order. An agent may write a
// response more than once as it grows, and the hub keeps the first it is sent.
std::vector<std::size_t> lastCopies(const std::vector<Message> &messages) {
    std::map<std::string, std::size_t> last;
    for (std::size_t i = 0; i < messages.size(); ++i)
        last.insert_or_assign(messages[i].id, i);
    std::vector<std::size_t> kept;
    kept.reserve(last.size());
    for (const auto &[id, index] : last)
        kept.push_back(index);
    std::sort(kept.begin(), kept.end());
    ALLOT_EXPECT(kept.size() <= messages.size());
    // The last message has no later copy, so it is always kept.
    ALLOT_EXPECT(messages.empty() || (!kept.empty() && kept.back() == messages.size() - 1));
    return kept;
}

// The messages of a scan at rows[from] to rows[to - 1], as the hub is to have them.
IngestBatch batchOf(const RelayService::Setup &setup, const ScanBatch &found, const std::vector<std::size_t> &rows,
                    std::size_t from, std::size_t to) {
    ALLOT_EXPECT(from < to && to <= rows.size());
    ALLOT_EXPECT(found.attributions.empty() || found.attributions.size() == found.messages.size());
    IngestBatch batch;
    batch.machine = setup.machine;
    batch.messages.reserve(to - from);
    for (std::size_t i = from; i < to; ++i) {
        PushedMessage pushed{setup.provider, found.messages[rows[i]], setup.account};
        if (pushed.message.recordedAccount)
            pushed.account = *pushed.message.recordedAccount;
        // The folder means nothing to the hub, and no path leaves the machine.
        pushed.message.project = setup.project;
        pushed.attribution = found.attributions.empty() ? setup.attribution : found.attributions[rows[i]];
        batch.messages.push_back(std::move(pushed));
    }
    return batch;
}
}  // namespace

bool RelayService::keep(const UsageCursor &sent, Report &report) {
    if (m_cursors.setCursor(m_setup.provider, sent))
        return true;
    report.problem = Problem::NotKept;
    return false;
}

bool RelayService::send(const ScanBatch &found, UsageCursor &sent, Report &report) {
    ALLOT_EXPECT(m_setup.batchSize > 0);
    ALLOT_EXPECT(found.ends.empty() || found.ends.size() == found.messages.size());
    const std::vector<std::size_t> rows = lastCopies(found.messages);
    for (std::size_t from = 0; from < rows.size(); from += m_setup.batchSize) {
        // What was sent before is kept: the rest goes with the next push.
        if (from > 0 && m_setup.outOfTime && m_setup.outOfTime()) {
            report.problem = Problem::OutOfTime;
            return false;
        }
        const std::size_t to = std::min(rows.size(), from + m_setup.batchSize);
        const IngestBatch batch = batchOf(m_setup, found, rows, from, to);
        ALLOT_EXPECT(!batch.messages.empty() && batch.messages.size() <= m_setup.batchSize);
        if (const Outcome taken = m_hub.send(batch); !taken.ok()) {
            report.problem = Problem::Refused;
            report.reason = taken.error;
            return false;
        }
        report.messages += static_cast<int>(to - from);
        // A long record that takes several requests keeps what got through, so
        // a push that runs out of time doesn't start it over for ever.
        if (to < rows.size() && !found.ends.empty()) {
            sent.positions.insert_or_assign(found.path, found.ends[rows[to - 1]]);
            if (!keep(sent, report))
                return false;
        }
    }
    return sendLimits(found, report);
}

bool RelayService::sendLimits(const ScanBatch &found, Report &report) {
    if (found.limits.empty())
        return true;
    IngestBatch batch;
    batch.machine = m_setup.machine;
    batch.limits = found.limits;
    for (LimitEvent &limit : batch.limits)
        limit.provider = m_setup.provider;
    // A limit is never a response: nothing here is counted as usage.
    ALLOT_EXPECT(batch.messages.empty() && batch.readings.empty());
    if (const Outcome taken = m_hub.send(batch); !taken.ok()) {
        report.problem = Problem::Refused;
        report.reason = taken.error;
        return false;
    }
    report.limits += static_cast<int>(batch.limits.size());
    ALLOT_EXPECT(report.limits > 0);
    return true;
}

RelayService::Report RelayService::relay() {
    ALLOT_EXPECT(!m_setup.provider.empty() && !m_setup.project.empty());
    Report report;
    UsageCursor sent = m_cursors.cursor(m_setup.provider);
    UsageCursor scanned = sent;
    const ScanResult result = m_usage.scanAll(scanned, [this, &sent, &report](const ScanBatch &found) {
        // A batch without a size belongs to the one before it, and goes with it.
        if (found.size > 0 && m_setup.outOfTime && m_setup.outOfTime()) {
            report.problem = Problem::OutOfTime;
            return -1;
        }
        const int before = report.messages;
        if (!send(found, sent, report))
            return -1;
        // Kept batch by batch: the program may be stopped before the scan ends.
        sent.positions.insert_or_assign(found.path, found.offset);
        for (const ProjectLink &link : found.projects) {
            if (link.path.empty())
                sent.projects.erase(link.folder);
            else
                sent.projects.insert_or_assign(link.folder, link.path);
        }
        return keep(sent, report) ? report.messages - before : -1;
    });
    report.unread = result.unread;
    // A scan stops early only when a batch was turned down, which says why itself.
    ALLOT_EXPECT(!result.failed || report.problem != Problem::None);
    if (result.unread > 0 && report.problem == Problem::None)
        report.problem = Problem::Unread;
    ALLOT_EXPECT(report.messages >= result.messages);
    return report;
}
