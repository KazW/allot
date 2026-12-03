#include "app/sessionservice.h"
#include "qtstd.h"

#include <algorithm>
#include <cstdint>

void SessionService::recordSession(const SessionEvent &event, const QString &account) {
    if (event.session.empty() || account.isEmpty())
        return;
    m_store.recordSession({event.session, toStd(account), m_clock.now(), m_provider.info().id});
}

SessionView SessionService::view(const SessionEvent &event, const Budgets &budgets, const QString &account) const {
    SessionView result;
    QStringList directories;
    directories.reserve(static_cast<qsizetype>(event.directories.size()));
    for (const std::string &directory : event.directories)
        directories << toQt(m_provider.projects().canonical(directory));
    // The transcript's folder names the project exactly; the working
    // directories are the fallback.
    const auto locate = [&] {
        for (const QString &directory : std::as_const(directories))
            if (!result.project)
                if (const ProjectUsage *p = result.report.find(toStd(directory)))
                    result.project = *p;
    };
    result.report = m_reports.build(budgets, {account});
    locate();
    // A folder with no usage yet is a project too, held to the default
    // budget and the reserve from its first prompt.
    const bool held = budgets.defaultBudget().isSet() || budgets.reserve().isSet();
    if (held && !result.project && !directories.isEmpty()) {
        result.report = m_reports.build(budgets, {account, false, {directories.first()}});
        locate();
    }
    return result;
}

SessionView SessionService::statusLine(const SessionEvent &event) {
    if (!event.transcript.empty())
        m_sync.scanUnit(toQt(event.transcript));

    // The status line runs in the session's environment, so this is
    // the account whose plan the numbers describe.
    const QString account = toQt(m_provider.accounts().currentAccount());
    const std::int64_t now = m_clock.now();
    recordSession(event, account);
    // The numbers are the headers of this session's last response, so they
    // are dated by that response, not by now: an idle session keeps showing
    // what was true when it last spoke.
    const std::int64_t spoke = m_store.lastMessageAt(m_provider.info().id, event.session);
    std::vector<Reading> readings = event.readings;
    for (auto &reading : readings) {
        reading.ts = spoke > 0 ? std::min(spoke, now) : now;
        reading.account = toStd(account);
    }
    m_readings.record(readings);

    Budgets budgets;
    // Unreadable budgets fail open: the status line shows usage without them.
    if (!m_budgets.load(budgets).ok())
        budgets = Budgets();
    return view(event, budgets, account);
}

std::optional<SessionView> SessionService::promptSubmitted(const SessionEvent &event) {
    if (!event.transcript.empty())
        m_sync.scanUnit(toQt(event.transcript));
    Budgets budgets;
    if (!m_budgets.load(budgets).ok())
        return std::nullopt;
    // Budgets are held against the plan of the account this session runs as.
    const QString account = toQt(m_provider.accounts().currentAccount());
    recordSession(event, account);
    return view(event, budgets, account);
}
