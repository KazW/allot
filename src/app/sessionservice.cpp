#include "app/sessionservice.h"

#include "app/calibration.h"
#include "domain/contract.h"

#include <algorithm>
#include <iterator>
#include <cstdint>

void SessionService::recordSession(const SessionEvent &event, const std::string &account) {
    if (event.session.empty() || account.empty())
        return;
    m_store.recordSession({event.session, account, m_clock.now(), m_provider.info().id});
}

SessionView SessionService::view(const SessionEvent &event, const Budgets &budgets, const std::string &account) const {
    SessionView result;
    std::vector<std::string> directories;
    directories.reserve(event.directories.size());
    std::transform(event.directories.cbegin(), event.directories.cend(), std::back_inserter(directories),
                   [this](const std::string &directory) { return m_provider.projects().canonical(directory); });
    // The transcript's folder names the project exactly; the working
    // directories are the fallback.
    const auto locate = [&] {
        for (const std::string &directory : directories)
            if (!result.project)
                if (const ProjectUsage *p = result.report.find(directory))
                    result.project = *p;
    };
    // A report has the provider's windows to answer from.
    ALLOT_EXPECT(!m_provider.info().windows.empty());
    result.report = m_reports.build(budgets, {account});
    locate();
    // A folder with no usage yet is a project too, held to the default
    // budget and the reserve from its first prompt.
    const bool held = budgets.defaultBudget().isSet() || budgets.reserve().isSet();
    if (held && !result.project && !directories.empty()) {
        result.report = m_reports.build(budgets, {account, false, {directories.front()}});
        locate();
    }
    // The report is of the account asked about, and a project found is one it lists.
    ALLOT_EXPECT(account.empty() || result.report.account.id == account);
    ALLOT_EXPECT(!result.project || !result.report.projects.empty());
    return result;
}

SessionView SessionService::statusLine(const SessionEvent &event) {
    if (!event.transcript.empty())
        m_sync.scanUnit(event.transcript);

    // The status line runs in the session's environment, so this is
    // the account whose plan the numbers describe.
    const std::string account = m_provider.accounts().currentAccount();
    const std::int64_t now = m_clock.now();
    recordSession(event, account);
    // The numbers are the headers of this session's last response, so they
    // are dated by that response, not by now: an idle session keeps showing
    // what was true when it last spoke.
    const std::int64_t spoke = m_store.lastMessageAt(m_provider.info().id, event.session);
    std::vector<Reading> readings;
    readings.reserve(event.readings.size());
    for (Reading reading : event.readings) {
        reading.ts = spoke > 0 ? std::min(spoke, now) : now;
        reading.account = account;
        // A reading is dated by the response it came from, or now: never later than now.
        ALLOT_EXPECT(reading.ts <= now);
        // A session resumed after its window rolled over shows current numbers
        // under an old response's date: they are of now. A header naming a
        // window that has not begun even by now is another plan's (a session
        // resumed under another account), and is not recorded.
        const WindowSpec *spec = m_provider.info().window(reading.window);
        if (spec && Calibration::predatesItsWindow(reading, spec->length))
            reading.ts = now;
        if (spec && Calibration::predatesItsWindow(reading, spec->length))
            continue;
        readings.push_back(reading);
    }
    // Readings are only left out.
    ALLOT_EXPECT(readings.size() <= event.readings.size());
    m_readings.record(readings);

    Budgets budgets;
    // Unreadable budgets fail open: the status line shows usage without them.
    if (!m_budgets.load(budgets).ok())
        budgets = Budgets();
    return view(event, budgets, account);
}

std::optional<SessionView> SessionService::promptSubmitted(const SessionEvent &event) {
    if (!event.transcript.empty())
        m_sync.scanUnit(event.transcript);
    Budgets budgets;
    if (!m_budgets.load(budgets).ok())
        return std::nullopt;
    // Budgets are held against the plan of the account this session runs as.
    const std::string account = m_provider.accounts().currentAccount();
    recordSession(event, account);
    SessionView answer = view(event, budgets, account);
    // The answer is from the report of the account the session runs as, and
    // from a prompt that was not turned away over unreadable budgets.
    ALLOT_EXPECT(account.empty() || answer.report.account.id == account);
    ALLOT_EXPECT(!answer.report.windows.empty());
    return answer;
}
