#include "app/attribution.h"

#include "domain/contract.h"

#include <algorithm>
#include <limits>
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
    // A window length divides reset times (owner), and a provider declares a window.
    ALLOT_EXPECT(!provider.windows.empty());
    ALLOT_EXPECT(m_length > 0);
    learnSpans(accounts, reader);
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
    // Whatever order the records came in, each session's spans are in time order.
    ALLOT_EXPECT(std::all_of(m_spans.cbegin(), m_spans.cend(), [](const auto &entry) {
        return std::is_sorted(entry.second.cbegin(), entry.second.cend(),
                              [](const Seen &x, const Seen &y) { return x.since < y.since; });
    }));
}

void Attribution::learnSession(const std::string &session, const std::vector<SessionSpan> &spans) {
    std::int64_t shared = std::numeric_limits<std::int64_t>::max();
    for (const SessionSpan &span : spans) {
        if (span.seatedHome)
            shared = std::min(shared, span.since);
        else
            m_spans[session].push_back({span.since, span.account});
    }
    if (shared == std::numeric_limits<std::int64_t>::max())
        return;
    // From its first moment when no other home ever held the session.
    const bool elsewhere =
        std::any_of(spans.cbegin(), spans.cend(), [](const SessionSpan &other) { return !other.seatedHome; });
    m_inSeatedHome.insert_or_assign(session, elsewhere ? shared : std::numeric_limits<std::int64_t>::min());
    ALLOT_EXPECT(m_inSeatedHome.count(session) == 1);
    // A session that began in the shared home and later ran in another home
    // (resumed under a pinned account) belongs to that home's account from
    // then on, as the seat no longer says where it ran.
    std::int64_t pinned = std::numeric_limits<std::int64_t>::max();
    for (const SessionSpan &span : spans)
        if (!span.seatedHome && span.since > shared)
            pinned = std::min(pinned, span.since);
    if (pinned != std::numeric_limits<std::int64_t>::max())
        m_pinnedFrom.insert_or_assign(session, pinned);
}

void Attribution::learnSpans(const AccountSource &accounts, const UsageReader &reader) {
    ALLOT_EXPECT(m_spans.empty());
    ALLOT_EXPECT(m_inSeatedHome.empty());
    for (const auto &[session, spans] : accounts.sessionSpans())
        learnSession(session, spans);
    const auto seats = reader.seatChanges(m_provider);
    std::transform(seats.cbegin(), seats.cend(), std::back_inserter(m_seats),
                   [](const SeatChange &seat) { return Seen{seat.since, seat.account}; });
    std::stable_sort(m_seats.begin(), m_seats.end(), [](const Seen &x, const Seen &y) { return x.since < y.since; });
    ALLOT_EXPECT(m_seats.empty() || m_seats.front().since <= m_seats.back().since);
}

void Attribution::learnSchedules(const UsageReader &reader, const PlanSource &source) {
    // Each account's primary window resets on its own schedule (Omarchy reports
    // it per account), so a "you've hit your weekly limit · resets <when>"
    // message names its account by the reset alone. That pins the session to
    // the account at that moment, and the account can't answer anyone until
    // the reset.
    ALLOT_EXPECT(m_phase.empty());
    ALLOT_EXPECT(m_length > 0);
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
    ALLOT_EXPECT(m_born.empty());
    // An account can't have answered before it existed.
    for (const auto &[session, list] : m_spans)
        for (const auto &span : list) {
            if (span.account == m_primary)
                continue;
            const auto born = m_born.find(span.account);
            if (born == m_born.end() || span.since < born->second)
                m_born.insert_or_assign(span.account, span.since);
        }
    // The primary account is the one that was always there.
    ALLOT_EXPECT(m_born.count(m_primary) == 0);
}

void Attribution::learnLimitHits(const UsageReader &reader) {
    // Last of the steps: it needs the schedules, and nothing was exhausted yet.
    ALLOT_EXPECT(m_exhausted.empty());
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
    // An account is only listed as exhausted with a hit to show for it, and no session has an empty list.
    ALLOT_EXPECT(
        std::all_of(m_exhausted.cbegin(), m_exhausted.cend(), [](const auto &entry) { return !entry.second.empty(); }));
    ALLOT_EXPECT(
        std::all_of(m_spans.cbegin(), m_spans.cend(), [](const auto &entry) { return !entry.second.empty(); }));
}

std::string Attribution::owner(std::int64_t resetsAt) const {
    const std::int64_t week = m_length;
    const std::int64_t slack = 2LL * 3600 * 1000;
    // The length divides below.
    ALLOT_EXPECT(week > 0);
    for (const auto &[holder, start] : m_phase) {
        std::int64_t offset = (resetsAt - start) % week;
        if (offset < 0)
            offset += week;
        // How far into the week the reset falls.
        ALLOT_EXPECT(offset >= 0 && offset < week);
        if (offset < slack || week - offset < slack)
            return holder;
    }
    return {};
}

bool Attribution::available(const std::string &candidate, std::int64_t ts) const {
    const auto born = m_born.find(candidate);
    // The primary account has no birth: it existed before any of the records.
    ALLOT_EXPECT(candidate != m_primary || born == m_born.end());
    if (born != m_born.end() && ts < born->second)
        return false;
    const auto exhausted = m_exhausted.find(candidate);
    if (exhausted == m_exhausted.end())
        return true;
    ALLOT_EXPECT(!exhausted->second.empty());
    return std::none_of(
        exhausted->second.begin(), exhausted->second.end(),
        [ts](std::pair<std::int64_t, std::int64_t> span) { return ts > span.first && ts < span.second; });
}

std::string Attribution::seatedAt(std::int64_t ts) const {
    // The history is in time order, so the last seat begun is the one at ts.
    ALLOT_EXPECT(std::is_sorted(m_seats.cbegin(), m_seats.cend(),
                                [](const Seen &x, const Seen &y) { return x.since < y.since; }));
    ALLOT_EXPECT(!m_primary.empty());
    std::string seated;
    for (const Seen &seat : m_seats)
        if (seat.since <= ts)
            seated = seat.account;
    // Before the first recorded seat, whoever held it first.
    if (seated.empty() && !m_seats.empty())
        seated = m_seats.front().account;
    return seated.empty() ? m_primary : seated;
}

std::string Attribution::account(const std::string &session, std::int64_t ts) const {
    // The rows recorded for a session in the seated home were of whoever
    // the process ran as, which under seating said nothing about its login.
    const auto inSeatedHome = m_inSeatedHome.find(session);
    if (inSeatedHome != m_inSeatedHome.end() && ts >= inSeatedHome->second) {
        const auto pinned = m_pinnedFrom.find(session);
        if (pinned == m_pinnedFrom.end() || ts < pinned->second)
            return seatedAt(ts);
    }
    static const std::vector<Seen> none;
    const auto found = m_spans.find(session);
    const std::vector<Seen> &spans = found != m_spans.end() ? found->second : none;
    // The latest span that has begun is the last one that has, so the list is in time order.
    ALLOT_EXPECT(
        std::is_sorted(spans.cbegin(), spans.cend(), [](const Seen &x, const Seen &y) { return x.since < y.since; }));
    ALLOT_EXPECT(found == m_spans.end() || !spans.empty());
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
