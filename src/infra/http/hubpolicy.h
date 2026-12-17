#pragma once

#include "domain/hub_policy.h"

#include <QByteArray>
#include <QString>
#include <optional>

// Reads the hub's policy from HuJSON (JSON with comments and trailing commas):
//   {
//     "groups": {"admin": ["alice"]},
//     "allot": [
//       {"principals": ["group:admin"], "capabilities": ["*"]},
//       {"principals": ["worker-*"], "capabilities": ["usage:push"]},
//       {"principals": ["lead"], "capabilities": ["readings:push"]},
//     ],
//   }
// Other sections belong to other services that share the file and are left
// alone. Nothing, with the reason, when a part that is the hub's is wrong.
// The largest policy read, in bytes, and the most groups, rules, or names in
// one list it may have: far more than a fleet needs, and little enough that
// reading it on every request stays cheap.
constexpr qsizetype MaxPolicyBytes = qsizetype{1024} * 1024;
constexpr qsizetype MaxPolicyEntries = 1000;

[[nodiscard]] std::optional<HubPolicy> parseHubPolicy(const QByteArray &text, QString *error);

// The text with its comments and trailing commas blanked out, so what is left
// is JSON and every character is still where it was.
[[nodiscard]] QByteArray plainJson(const QByteArray &hujson);
