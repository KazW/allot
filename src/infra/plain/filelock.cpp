#include "infra/plain/filelock.h"

#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <filesystem>
#include <memory>
#include <utility>
#include <string>
#include <sys/file.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;

namespace Plain {
FileLock::FileLock(const std::string &path, std::chrono::milliseconds wait)
    : m_file(::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600)) {
    if (m_file < 0)
        return;
    constexpr std::chrono::milliseconds Pause{50};
    // loop bound: the wait, in pauses
    for (std::chrono::milliseconds waited{0};; waited += Pause) {
        m_held = ::flock(m_file, LOCK_EX | LOCK_NB) == 0;
        if (m_held || (errno != EWOULDBLOCK && errno != EINTR) || waited >= wait)
            return;
        std::this_thread::sleep_for(Pause);
    }
}

FileLock::~FileLock() {
    if (m_file >= 0)
        ::close(m_file);
}

bool makePrivateFolder(const std::string &path) {
    std::error_code error;
    fs::create_directories(path, error);
    const fs::file_status found = fs::status(path, error);
    if (error || !fs::is_directory(found))
        return false;
    // One that was there already may be open to others.
    if ((found.permissions() & (fs::perms::group_all | fs::perms::others_all)) != fs::perms::none)
        fs::permissions(path, fs::perms::owner_all, error);
    return !error;
}

bool PushLockFiles::lock(const std::string &provider) {
    // One push at a time in this process too.
    if (m_held.count(provider) > 0 || !makePrivateFolder(m_folder))
        return false;
    auto file = std::make_unique<FileLock>(m_folder + "/push-" + provider + ".lock", m_wait);
    if (!file->held())
        return false;
    m_held.emplace(provider, std::move(file));
    return true;
}

void PushLockFiles::unlock(const std::string &provider) { m_held.erase(provider); }
}
