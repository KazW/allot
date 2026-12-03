#include "app/attribution.h"

#include <algorithm>
#include <iterator>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

Attribution::Attribution(const ProviderInfo &provider, const UsageReader &reader, const PlanSource &source,
                         const AccountSource &accounts)
    : m_primary(accounts.accounts().primary()), m_provider(provider.id), m_window(provider.primary().id),
      m_length(provider.primary().length) {
    for (const auto &[session, spans] : accounts.sessionSpans())
        for (const SessionSpan &span : spans)
            m_spans[session].push_back({span.since, span.account});
    const auto all = accounts.accounts().all();
    m_accounts.reserve(all.size());
    std::transform(all.cbegin(), all.cend(), std::back_inserter(m_accounts),
                   [](const Account &known) { return known.id; });
    const auto answered = reader.sessionAccounts(m_provider);
    for (const SessionAccount &s : answered) {
        auto &spans = m_spans[s.session];
        spans.push_back({s.since, s.account});
    }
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
    scheduled.provider = m_provider;
    scheduled.window = m_window;
    scheduled.withAccount = true;
    scheduled.withReset = true;
    const auto stored = reader.readings(scheduled);
    std::for_each(stored.cbegin(), stored.cend(),
                  [this](const Reading &r) { m_phase.insert_or_assign(r.account, r.resetsAt); });
    // The schedule stays right even when the source's numbers for an account
    // are stale (a lapsed token), so it's read from its record directly.
    for (const auto &[holder, reset] : source.scheduleResets())
        m_phase.emplace(holder, reset);
}

void Attribution::learnBirths() {
    // An account can't have answered before it existed.
    for (const auto &[session, list] : m_spans)
        for (const auto &span : list) {
            if (span.account == m_primary)
                continue;
            const auto born = m_born.find(span.account);
            if (born == m_born.end() || span.since < born->second)
                m_born.insert_or_assign(span.account, span.since);
        }
}

void Attribution::learnLimitHits(const UsageReader &reader) {
    ReadingQuery hits;
    hits.provider = m_provider;
    hits.window = m_window;
    hits.source = std::string(Sources::LimitHit);
    hits.atLeast = 100;
    for (const Reading &hit : reader.readings(hits)) {
        const std::string holder = owner(hit.resetsAt);
        if (holder.empty())
            continue;
        m_spans[hit.session].push_back({hit.ts, holder});
        m_exhausted[holder].emplace_back(hit.ts, hit.resetsAt);
    }
    for (auto &[session, list] : m_spans)
        std::stable_sort(list.begin(), list.end(), [](const Seen &x, const Seen &y) { return x.since < y.since; });
}

std::string Attribution::owner(std::int64_t resetsAt) const {
    const std::int64_t week = m_length;
    const std::int64_t slack = 2LL * 3600 * 1000;
    for (const auto &[holder, start] : m_phase) {
        std::int64_t offset = (resetsAt - start) % week;
        if (offset < 0)
            offset += week;
        if (offset < slack || week - offset < slack)
            return holder;
    }
    return {};
}

bool Attribution::available(const std::string &candidate, std::int64_t ts) const {
    const auto born = m_born.find(candidate);
    if (born != m_born.end() && ts < born->second)
        return false;
    const auto exhausted = m_exhausted.find(candidate);
    if (exhausted == m_exhausted.end())
        return true;
    return std::none_of(
        exhausted->second.begin(), exhausted->second.end(),
        [ts](std::pair<std::int64_t, std::int64_t> span) { return ts > span.first && ts < span.second; });
}

std::string Attribution::account(const std::string &session, std::int64_t ts) const {
    static const std::vector<Seen> none;
    const auto found = m_spans.find(session);
    const std::vector<Seen> &spans = found != m_spans.end() ? found->second : none;
    // The latest account the session was seen running as, unless that
    // account had already hit its weekly limit: then the response came from
    // another one (the switcher moved the session, or it was resumed there).
    std::string best;
    for (const auto &span : spans)
        if (span.since <= ts && available(span.account, ts))
            best = span.account;
    if (!best.empty())
        return best;
    if (!spans.empty() && available(spans.front().account, ts))
        return spans.front().account;
    if (available(m_primary, ts))
        return m_primary;
    const auto open = std::find_if(m_accounts.cbegin(), m_accounts.cend(),
                                   [this, ts](const std::string &candidate) { return available(candidate, ts); });
    if (open != m_accounts.cend())
        return *open;
    // Every candidate was out (extra usage, or a hit message itself): the
    // session's latest known candidate.
    for (const auto &span : spans)
        if (span.since <= ts)
            best = span.account;
    return !best.empty() ? best : m_primary;
}
