#pragma once

#include "domain/push_outbox.h"

#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace Plain {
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

// One lock file for each provider in a private folder: push-<provider>.lock.
class PushLockFiles : public PushLock {
  public:
    PushLockFiles(std::string folder, std::chrono::milliseconds wait) : m_folder(std::move(folder)), m_wait(wait) {}

    [[nodiscard]] bool lock(const std::string &provider) override;
    void unlock(const std::string &provider) override;

  private:
    std::string m_folder;
    std::chrono::milliseconds m_wait;
    std::map<std::string, std::unique_ptr<FileLock>> m_held;
};
}
