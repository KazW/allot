#include "app/attribution.h"
#include "qtstd.h"

#include <algorithm>
#include <cstdint>

Attribution::Attribution(const ProviderInfo &provider, const UsageReader &reader, const PlanSource &source,
                         const AccountSource &accounts)
    : m_primary(toQt(accounts.accounts().primary())), m_provider(toQt(provider.id)),
      m_window(toQt(provider.primary().id)), m_length(provider.primary().length) {
    for (const auto &[session, spans] : accounts.sessionSpans())
        for (const SessionSpan &span : spans)
            m_spans[toQt(session)].append({span.since, toQt(span.account)});
    for (const auto &account : accounts.accounts().all())
        m_accounts.append(toQt(account.id));
    for (const SessionAccount &s : reader.sessionAccounts(toStd(m_provider)))
        m_spans[toQt(s.session)].append({s.since, toQt(s.account)});
    learnSchedules(reader, source);
    learnBirths();
    learnLimitHits(reader);
}

void Attribution::learnSchedules(const UsageReader &reader, const PlanSource &source) {
    // Each account's primary window resets on its own schedule (Omarchy reports
    // it per account), so a "you've hit your weekly limit · resets <when>"
    // message names its account by the reset alone. That pins the session to
    // the account at that moment, and the account can't answer anyone until
    // the reset.
    ReadingQuery scheduled;
    scheduled.provider = toStd(m_provider);
    scheduled.window = toStd(m_window);
    scheduled.withAccount = true;
    scheduled.withReset = true;
    for (const Reading &r : reader.readings(scheduled))
        m_phase.insert(toQt(r.account), r.resetsAt);
    // The schedule stays right even when the source's numbers for an account
    // are stale (a lapsed token), so it's read from its record directly.
    for (const auto &[account, reset] : source.scheduleResets())
        if (!m_phase.contains(toQt(account)))
            m_phase.insert(toQt(account), reset);
}

void Attribution::learnBirths() {
    // An account can't have answered before it existed.
    for (const auto &list : std::as_const(m_spans))
        for (const auto &span : list)
            if (span.account != m_primary && (!m_born.contains(span.account) || span.since < m_born[span.account]))
                m_born[span.account] = span.since;
}

void Attribution::learnLimitHits(const UsageReader &reader) {
    ReadingQuery hits;
    hits.provider = toStd(m_provider);
    hits.window = toStd(m_window);
    hits.source = std::string(Sources::LimitHit);
    hits.atLeast = 100;
    for (const Reading &hit : reader.readings(hits)) {
        const QString account = owner(hit.resetsAt);
        if (account.isEmpty())
            continue;
        m_spans[toQt(hit.session)].append({hit.ts, account});
        m_exhausted[account].append({hit.ts, hit.resetsAt});
    }
    for (auto &list : m_spans)
        std::sort(list.begin(), list.end(), [](const Seen &x, const Seen &y) { return x.since < y.since; });
}

QString Attribution::owner(std::int64_t resetsAt) const {
    const std::int64_t week = m_length;
    const std::int64_t slack = 2LL * 3600 * 1000;
    for (auto it = m_phase.begin(); it != m_phase.end(); ++it) {
        std::int64_t offset = (resetsAt - it.value()) % week;
        if (offset < 0)
            offset += week;
        if (offset < slack || week - offset < slack)
            return it.key();
    }
    return {};
}

bool Attribution::available(const QString &account, std::int64_t ts) const {
    if (m_born.contains(account) && ts < m_born.value(account))
        return false;
    const auto exhausted = m_exhausted.value(account);
    return std::none_of(exhausted.begin(), exhausted.end(), [ts](const QPair<std::int64_t, std::int64_t> &span) {
        return ts > span.first && ts < span.second;
    });
}

QString Attribution::account(const QString &session, std::int64_t ts) const {
    const QVector<Seen> spans = m_spans.value(session);
    // The latest account the session was seen running as, unless that
    // account had already hit its weekly limit: then the response came from
    // another one (the switcher moved the session, or it was resumed there).
    QString best;
    for (const auto &span : spans)
        if (span.since <= ts && available(span.account, ts))
            best = span.account;
    if (!best.isEmpty())
        return best;
    if (!spans.isEmpty() && available(spans.first().account, ts))
        return spans.first().account;
    if (available(m_primary, ts))
        return m_primary;
    for (const auto &account : m_accounts)
        if (available(account, ts))
            return account;
    // Every account was out (extra usage, or a hit message itself): the
    // session's latest known account.
    for (const auto &span : spans)
        if (span.since <= ts)
            best = span.account;
    return !best.isEmpty() ? best : m_primary;
}
