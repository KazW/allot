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
// Times are ms since epoch. A field of the wrong type leaves the item empty
// there, for the service to refuse. What sends one is infra/plain/hubwire.h.

// The push in `json`; false, with the reason, when it isn't one at all.
[[nodiscard]] bool readBatch(const QJsonObject &json, IngestBatch *batch, QString *error);

[[nodiscard]] QJsonObject countJson(IngestCount count);
// {"at": ms, "freshForSeconds": N, "recommended": "p-work" or null (no pool
//  is fresh: route as if the hub weren't there), "pools": [{"id", "provider",
//  "account", "headroom", "tightest", "updatedAt", "ageSeconds", "fresh",
//  "stale", "windows": [{"window", "percent", "resetsAt", "at"}]}]}
[[nodiscard]] QJsonObject poolsJson(const HubService::PoolsAnswer &answer);
// What `allot status --json` prints (see reportjson.h), over every machine's
// usage, and "machines": [{"name", "lastPush"}]. The answer has a report.
[[nodiscard]] QJsonObject statusJson(const FleetReports::Answer &answer);
// A dispatcher's answer: {"provider", "account", "project", "priority",
//  "verdict": "ok"|"near"|"over"|"reserve", "allow", "fresh", "stale",
//  "resetsAt": ms or null, "reason": "within budget"}. The answer has no problem.
[[nodiscard]] QJsonObject budgetJson(const FleetReports::BudgetAnswer &answer);
// Why the decision is what it is, in a few words, for a dispatcher's log.
[[nodiscard]] QString dispatchReason(const DispatchDecision &decision);
