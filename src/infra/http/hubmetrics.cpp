#include "infra/http/hubmetrics.h"

#include "qtstd.h"

#include <QStringList>

namespace {
// A label's value, escaped as the format asks: backslash, quote and newline.
QByteArray label(const QString &value) {
    QByteArray text = value.toUtf8();
    text.replace('\\', "\\\\").replace('"', "\\\"").replace('\n', "\\n");
    return '"' + text + '"';
}

QByteArray number(double value) { return QByteArray::number(value, 'g', 15); }

QByteArray number(std::uint64_t value) { return QByteArray::number(static_cast<qulonglong>(value)); }

// The HELP and TYPE lines that start a metric.
QByteArray header(const char *name, const char *type, const char *help) {
    return QByteArray("# HELP ") + name + ' ' + help + "\n# TYPE " + name + ' ' + type + '\n';
}

QByteArray poolsText(const HubService::PoolsAnswer &answer, bool withPools) {
    QByteArray count = header("allot_hub_pools", "gauge", "Pools (an account of a plan) the hub knows.")
                       + "allot_hub_pools " + number(static_cast<std::uint64_t>(answer.pools.size())) + '\n';
    if (!withPools)
        return count;
    // No window label: the tightest window changes, and with it would the series.
    QByteArray headroom = header("allot_hub_pool_headroom_percent", "gauge",
                                 "Percent left on the pool's tightest window, as its latest readings have it, or "
                                 "estimated from a token cap; 0 while it is limited, and no sample while it isn't "
                                 "known.");
    QByteArray age = header("allot_hub_pool_age_seconds", "gauge", "Seconds since the pool's newest reading.");
    QByteArray limited =
        header("allot_hub_pool_limited", "gauge", "Whether the pool hit its limit and hasn't been let go of it.");
    QByteArray fresh =
        header("allot_hub_pool_fresh", "gauge", "Whether the pool was read recently enough to route work by.");
    for (const Pool &pool : answer.pools) {
        const QByteArray id = "{pool=" + label(toQt(pool.id));
        const QByteArray whole =
            id + ",provider=" + label(toQt(pool.provider)) + ",account=" + label(toQt(pool.account)) + "} ";
        if (pool.headroomKnown())
            headroom += "allot_hub_pool_headroom_percent" + whole + number(pool.headroom) + '\n';
        limited += "allot_hub_pool_limited" + whole + (pool.limited ? "1" : "0") + '\n';
        age += "allot_hub_pool_age_seconds" + id + "} "
               + number(static_cast<double>(answer.at - pool.updatedAt) / 1000.0) + '\n';
        fresh += "allot_hub_pool_fresh" + id + "} " + (pool.fresh ? "1" : "0") + '\n';
    }
    return count + headroom + age + fresh + limited;
}
}  // namespace

QString HubMetrics::route(const QString &path) {
    static const QStringList routes{"/v1/health", "/v1/ingest", "/v1/pools", "/v1/status",
                                    "/v1/budget", "/v1/select", "/metrics"};
    return routes.contains(path) ? path : QStringLiteral("other");
}

void HubMetrics::answered(const QString &path, int status) { ++m_requests[{route(path), status}]; }

void HubMetrics::ingested(const IngestCount &count) {
    m_messages += static_cast<std::uint64_t>(count.messages);
    m_readings += static_cast<std::uint64_t>(count.readings);
    m_limits += static_cast<std::uint64_t>(count.limits);
    m_duplicates += static_cast<std::uint64_t>(count.duplicates);
    m_refused += static_cast<std::uint64_t>(count.refused);
}

QByteArray HubMetrics::text(const HubService::PoolsAnswer &pools, bool healthy, bool withPools) const {
    QByteArray text = header("allot_hub_requests_total", "counter", "Requests answered, by route and status.");
    for (const auto &[key, count] : m_requests)
        text += "allot_hub_requests_total{route=" + label(key.first) + ",status=\"" + QByteArray::number(key.second)
                + "\"} " + number(count) + '\n';
    text += header("allot_hub_ingested_messages_total", "counter", "Responses pushes stored anew.")
            + "allot_hub_ingested_messages_total " + number(m_messages) + '\n';
    text += header("allot_hub_ingested_readings_total", "counter", "Plan readings pushes stored anew.")
            + "allot_hub_ingested_readings_total " + number(m_readings) + '\n';
    text += header("allot_hub_ingested_limits_total", "counter", "Limits hit that pushes stored anew.")
            + "allot_hub_ingested_limits_total " + number(m_limits) + '\n';
    text += header("allot_hub_duplicate_items_total", "counter", "Items pushed that the hub already had.")
            + "allot_hub_duplicate_items_total " + number(m_duplicates) + '\n';
    text += header("allot_hub_refused_items_total", "counter", "Items refused as malformed.")
            + "allot_hub_refused_items_total " + number(m_refused) + '\n';
    text += header("allot_hub_database_up", "gauge", "Whether the hub's database answers.") + "allot_hub_database_up "
            + (healthy ? "1" : "0") + '\n';
    return text + poolsText(pools, withPools);
}
