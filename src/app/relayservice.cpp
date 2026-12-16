#include "app/relayservice.h"

#include "domain/contract.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

bool RelayService::send(const ScanBatch &found, Report &report) {
    ALLOT_EXPECT(m_setup.batchSize > 0);
    for (std::size_t from = 0; from < found.messages.size(); from += m_setup.batchSize) {
        const std::size_t to = std::min(found.messages.size(), from + m_setup.batchSize);
        IngestBatch batch;
        batch.machine = m_setup.machine;
        batch.messages.reserve(to - from);
        for (std::size_t i = from; i < to; ++i) {
            PushedMessage pushed{m_setup.provider, found.messages[i], m_setup.account};
            // The folder means nothing to the hub, and no path leaves the machine.
            pushed.message.project = m_setup.project;
            batch.messages.push_back(std::move(pushed));
        }
        ALLOT_EXPECT(!batch.messages.empty() && batch.messages.size() <= m_setup.batchSize);
        if (const Outcome sent = m_hub.send(batch); !sent.ok()) {
            report.error = sent.error;
            return false;
        }
        report.messages += static_cast<int>(to - from);
    }
    return true;
}

RelayService::Report RelayService::relay() {
    ALLOT_EXPECT(!m_setup.provider.empty() && !m_setup.machine.empty() && !m_setup.project.empty());
    Report report;
    UsageCursor sent = m_cursors.cursor(m_setup.provider);
    UsageCursor scanned = sent;
    const ScanResult result = m_usage.scanAll(scanned, [this, &sent, &report](const ScanBatch &found) {
        if (!send(found, report))
            return -1;
        // Kept batch by batch: the program may be stopped before the scan ends.
        sent.positions.insert_or_assign(found.path, found.offset);
        for (const ProjectLink &link : found.projects)
            sent.projects.insert_or_assign(link.folder, link.path);
        if (!m_cursors.setCursor(m_setup.provider, sent)) {
            report.error = "Sent, but couldn't record how far: it will be sent again";
            return -1;
        }
        return static_cast<int>(found.messages.size());
    });
    if (result.failed && report.error.empty())
        report.error = "Couldn't read all of the records";
    ALLOT_EXPECT(report.messages >= result.messages);
    return report;
}
