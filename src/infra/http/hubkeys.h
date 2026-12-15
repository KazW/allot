#pragma once

#include <QString>

// The hub's access keys: "alk_" and 43 characters of URL-safe base64 (256
// random bits). The hub keeps only each key's hash.
[[nodiscard]] QString newHubKey();
// The SHA-256 of a key, in hex: what the hub stores and looks a key up by.
[[nodiscard]] QString hubKeyHash(const QString &key);
