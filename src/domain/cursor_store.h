#pragma once

#include "domain/usage_source.h"

#include <string>

// Where a machine that keeps no usage of its own remembers how far it has read
// and sent each provider's records.
class CursorStore {
  public:
    CursorStore() = default;
    CursorStore(const CursorStore &) = delete;
    CursorStore &operator=(const CursorStore &) = delete;
    CursorStore(CursorStore &&) = delete;
    CursorStore &operator=(CursorStore &&) = delete;
    virtual ~CursorStore() = default;
    // Empty when nothing was ever sent, or what was kept can't be read: then
    // everything is sent again, which the hub takes once.
    [[nodiscard]] virtual UsageCursor cursor(const std::string &provider) const = 0;
    [[nodiscard]] virtual bool setCursor(const std::string &provider, const UsageCursor &cursor) = 0;
};
