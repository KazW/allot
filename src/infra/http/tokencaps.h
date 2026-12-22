#pragma once

#include "domain/pools.h"

#include <QByteArray>
#include <QString>
#include <map>
#include <optional>
#include <string>

// Reads the token caps of `provider`'s accounts, by their names in the fleet,
// from HuJSON (see plainJson):
//   {
//     "openai-chatgpt": [
//       {"account": "work", "windows": {"5h": 2000000, "7d": 30000000}},
//     ],
//   }
// Either window may be left out. Nothing, with the reason, when it is
// anything else: a mistyped name would silently estimate nothing.
[[nodiscard]] std::optional<std::map<std::string, TokenCap>> parseTokenCaps(const QByteArray &text,
                                                                            const QString &provider, QString *error);
