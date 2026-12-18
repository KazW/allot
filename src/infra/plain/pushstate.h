#pragma once

#include "domain/cursor_store.h"

#include <string>
#include <utility>

namespace Plain {
// Cursors as files in a folder of this program's own, one for each provider:
// {"positions": [["/path", "12"]], "projects": [["folder", "/path"]]}. Positions
// are text: one may be a 63-bit checksum, more than a JSON number holds. Each is
// replaced whole, so one cut off half-way leaves the last one.
class CursorFiles : public CursorStore {
  public:
    explicit CursorFiles(std::string folder) : m_folder(std::move(folder)) {}

    [[nodiscard]] UsageCursor cursor(const std::string &provider) const override;
    [[nodiscard]] bool setCursor(const std::string &provider, const UsageCursor &sent) override;

  private:
    [[nodiscard]] std::string fileOf(const std::string &provider) const;

    std::string m_folder;
};
}
