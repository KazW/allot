#pragma once

#include <cstdint>
#include <string_view>

namespace Plain {
// An ISO 8601 date and time ("2026-12-03T01:42:34.125Z", or with an offset
// like +01:00) as ms since the epoch; 0 for any other text. A time without a
// zone is this machine's, as it is to Qt.
std::int64_t parseIsoTime(std::string_view text);
}
