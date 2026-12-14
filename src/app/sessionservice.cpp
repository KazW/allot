#include "app/sessionservice.h"

#include "app/calibration.h"
#include "domain/contract.h"

#include <algorithm>
#include <cmath>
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
                   [this](const std::string &directory) {
                       const std::string path = m_provider.projects().canonical(directory);
                       return m_keys != nullptr ? m_keys->of(path) : path;
                   });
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

bool SessionService::newerThanItsResponse(const Reading &reading, const SessionEvent &event, std::int64_t spoke) const {
    ALLOT_EXPECT(spoke > 0);
    Reading series = reading;
    series.provider = m_provider.info().id;
    series.session = event.session;
    // The session already showed another number for this window, so this one
    // came after it. The same number again, already recorded since that
    // response, is an idle session repeating itself: the contradiction that
    // dated it now the first time is no reason to date it now again.
    if (const auto shown = m_store.latestReading(series)) {
        if (std::abs(shown->percent - reading.percent) > 1e-9)
            return true;
        if (shown->ts >= spoke)
            return false;
    }
    // Otherwise the plan's own readings after that response: this reading,
    // dated there, is set aside by the rule the calibration applies to it.
    ReadingQuery query;
    query.provider = series.provider;
    query.window = reading.window;
    query.since = spoke;
    series.ts = spoke;
    std::vector<Reading> dated{series};
    const std::vector<Reading> stored = m_store.readings(query);
    std::copy_if(stored.cbegin(), stored.cend(), std::back_inserter(dated),
                 [&reading](const Reading &other) { return other.account == reading.account; });
    // The reading is first, as the others are no earlier than it.
    ALLOT_EXPECT(std::all_of(dated.cbegin() + 1, dated.cend(), [spoke](const Reading &o) { return o.ts >= spoke; }));
    return Calibration::contradicted(dated, 0);
}

SessionView SessionService::statusLine(const SessionEvent &event) {
    if (!event.transcript.empty())
        m_sync.scanUnit(event.transcript);

    // The status line runs in the session's environment, so this is
    // the account whose plan the numbers describe.
    const std::string account = m_provider.accounts().currentAccount();
    const std::int64_t now = m_clock.now();
    recordSession(event, account);
    // An idle session keeps showing the headers of its last response, so its
    // numbers are dated by that response, not by now. A session that wakes
    // shows the plan's numbers of now before its new response is scanned, so
    // numbers that differ from what the session showed, or that the plan's
    // record soon after that response contradicts, are of now.
    const std::int64_t spoke = m_store.lastMessageAt(m_provider.info().id, event.session);
    std::vector<Reading> readings;
    readings.reserve(event.readings.size());
    for (Reading reading : event.readings) {
        reading.account = account;
        const bool backdate = spoke > 0 && spoke < now && !newerThanItsResponse(reading, event, spoke);
        reading.ts = backdate ? spoke : now;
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
