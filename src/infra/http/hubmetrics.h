#pragma once

#include "app/hubservice.h"
#include "domain/hub_store.h"

#include <QByteArray>
#include <QString>
#include <cstdint>
#include <map>
#include <utility>

// What the hub has done since it started and how its pools stand, for
// `GET /metrics` in Prometheus' text format. A hub's listeners share one, so
// it counts the requests of each.
class HubMetrics {
  public:
    // A request answered, under its route and with its status.
    void answered(const QString &path, int status);
    // A push stored, with what of it was taken and refused.
    void ingested(const IngestCount &count);

    // Every metric, with the pools as they are now and whether the database
    // answers. Each pool's own series (its id, provider and account, its
    // headroom and age) are there only `withPools`, for a caller who may read
    // the pools; without it, only how many there are.
    [[nodiscard]] QByteArray text(const HubService::PoolsAnswer &pools, bool healthy, bool withPools) const;

    // The route a path counts under: one of the hub's, or "other", so that
    // requests for made-up paths can't add a series each.
    [[nodiscard]] static QString route(const QString &path);

    // Prometheus' text exposition format, version 0.0.4.
    static constexpr const char *ContentType = "text/plain; version=0.0.4; charset=utf-8";

  private:
    std::map<std::pair<QString, int>, std::uint64_t> m_requests;
    std::uint64_t m_messages = 0;
    std::uint64_t m_readings = 0;
    std::uint64_t m_limits = 0;
    std::uint64_t m_duplicates = 0;
    std::uint64_t m_refused = 0;
};
