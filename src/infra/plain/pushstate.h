#pragma once

#include "domain/cursor_store.h"

#include <chrono>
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

// Held by one process at a time, so two pushes of the same records don't
// overlap. Let go when it is destroyed or the process ends, however it ends.
class FileLock {
  public:
    // Waits at most this long for another holder.
    FileLock(const std::string &path, std::chrono::milliseconds wait);
    ~FileLock();
    FileLock(const FileLock &) = delete;
    FileLock &operator=(const FileLock &) = delete;
    FileLock(FileLock &&) = delete;
    FileLock &operator=(FileLock &&) = delete;

    [[nodiscard]] bool held() const { return m_held; }

  private:
    int m_file = -1;
    bool m_held = false;
};

// Makes a folder only this user can read; true when it is there.
[[nodiscard]] bool makePrivateFolder(const std::string &path);
}
