#pragma once

#include "app/fleetreports.h"
#include "app/hubservice.h"
#include "domain/hub_store.h"

#include <QJsonObject>
#include <QString>

// The hub's wire format. A push:
// {"machine": "laptop",
//  "messages": [{"provider": "p", "id": "msg_1", "ts": 1, "project": "allot",
//                "session": "s", "model": "m", "family": "f", "account": "work",
//                "input": 1, "output": 2, "cw5m": 0, "cw1h": 0, "cr": 3}],
//  "readings": [{"provider": "p", "ts": 1, "source": "statusline", "window": "weekly",
//                "percent": 42.5, "resetsAt": 2, "session": "s", "account": "work"}]}
// A response without an account is one the machine didn't know it for.
// A message or limit may have an "attribution": {"agentId", "runtime",
// "flowTeamId", "flowProjectId", "flowInstanceId", "flowWorkItemId",
// "flowWorkerRunId", "turnId"}, each left out when not known. This hub accepts
// it and doesn't keep it; it never changes what counts as a duplicate.
// Times are ms since epoch. ProtoJSON is read too: an integer may be a decimal
// string, and resetsAt and retryAt may be resets_at and retry_at. A field of
// the wrong type leaves the item empty there, for the service to refuse. What
// sends one is infra/plain/hubwire.h.

// The push in `json`; false, with the reason, when it isn't one at all.
[[nodiscard]] bool readBatch(const QJsonObject &json, IngestBatch *batch, QString *error);

[[nodiscard]] QJsonObject countJson(const IngestCount &count);
// One window of a pool: {"window", "percent", "resetsAt" (ms; null when not
//  running or not known), "at", "label",
//  "shortLabel", "primary", "remaining", "lengthSeconds" (null: not declared),
//  "active", "startedAt", "pacePercent", "paceDelta" (ms and points; null when
//  it isn't running or has no length), "paceStatus": "idle"|"under"|"on"|"over"|"critical"}.
[[nodiscard]] QJsonObject poolWindowJson(const PoolWindow &w);
// {"at": ms, "freshForSeconds": N, "recommended": "p-work" or null (no pool
//  is fresh: route as if the hub weren't there), "pools": [{"id", "provider",
//  "account", "headroom", "tightest", "updatedAt", "ageSeconds", "fresh",
//  "stale", "windows": [poolWindowJson]}]}
[[nodiscard]] QJsonObject poolsJson(const HubService::PoolsAnswer &answer);
// What `allot status --json` prints (see reportjson.h), over every machine's
// usage, and "machines": [{"name", "lastPush"}]. The windows' objects are also
// in maps by window id: "windowReports", and "windowUsage" in each project.
// The answer has a report.
[[nodiscard]] QJsonObject statusJson(const FleetReports::Answer &answer);
// A dispatcher's answer: {"provider", "account", "project", "priority",
//  "verdict": "ok"|"near"|"over"|"reserve", "allow", "fresh", "stale",
//  "resetsAt": ms or null, "reason": "within budget"}. The answer has no problem.
[[nodiscard]] QJsonObject budgetJson(const FleetReports::BudgetAnswer &answer);
// Why the decision is what it is, in a few words, for a dispatcher's log.
[[nodiscard]] QString dispatchReason(const DispatchDecision &decision);
// A selection request (POST /v1/select):
// {"project": "x", "priority": "normal", "strategy": "drain_soonest_reset",
//  "avoid_cold_start": true, "candidates": [{"id": "opaque", "tier": "subscription"|"overflow"|"api",
//  "allot": {"provider": "p", "account": "a", "group": ""}}]}
// A candidate's provider, account and group may be at its top level instead
// of under "allot"; other fields are ignored. False, with the reason, when
// it isn't one.
[[nodiscard]] bool readSelect(const QJsonObject &json, FleetReports::SelectQuestion *question, QString *error);
// The answer: {"allow", "selected": {"id", "provider", "account", "group",
//  "tier"} or null, "verdict", "fresh", "stale", "resetsAt": ms or null,
//  "reason", "ranked": [{"id", "provider", "account", "group", "tier",
//  "allow", "verdict", "fresh", "stale", "headroom": percent or null,
//  "resetsAt", "windows": [{"window", "percent", "resetsAt", "active"}],
//  "reason"}]}. The answer has no problem.
[[nodiscard]] QJsonObject selectJson(const FleetReports::SelectQuestion &question,
                                     const FleetReports::SelectAnswer &answer);
