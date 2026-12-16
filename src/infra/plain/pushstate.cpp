#include "infra/plain/pushstate.h"

#include "infra/plain/files.h"
#include "infra/plain/json.h"

#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <string>
#include <sys/file.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;

namespace Plain {
namespace {
// 0, from which a file is read again, when the text isn't a number that fits.
std::int64_t wholeNumber(const std::string &text) {
    std::int64_t value = 0;
    const char *last = std::next(text.data(), static_cast<std::ptrdiff_t>(text.size()));
    const auto [end, error] = std::from_chars(text.data(), last, value);
    return error == std::errc() && end == last ? value : 0;
}
}  // namespace

std::string CursorFiles::fileOf(const std::string &provider) const { return m_folder + "/push-" + provider + ".json"; }

UsageCursor CursorFiles::cursor(const std::string &provider) const {
    const std::string text = readFile(fileOf(provider));
    const Json json(text);
    UsageCursor kept;
    for (JsonValue pair = json.root()["positions"].first(); pair.exists(); pair = pair.next())
        kept.positions.insert_or_assign(pair.first().text(), wholeNumber(pair.first().next().text()));
    for (JsonValue pair = json.root()["projects"].first(); pair.exists(); pair = pair.next())
        kept.projects.insert_or_assign(pair.first().text(), pair.first().next().text());
    return kept;
}

bool CursorFiles::setCursor(const std::string &provider, const UsageCursor &sent) {
    std::string text = R"({"positions":[)";
    const char *comma = "";
    for (const auto &[path, position] : sent.positions) {
        text += comma + ("[" + jsonString(path)) + "," + jsonString(std::to_string(position)) + "]";
        comma = ",\n";
    }
    text += R"(],"projects":[)";
    comma = "";
    for (const auto &[folder, path] : sent.projects) {
        text += comma + ("[" + jsonString(folder)) + "," + jsonString(path) + "]";
        comma = ",\n";
    }
    text += "]}\n";

    const std::string file = fileOf(provider);
    const std::string next = file + ".new";
    std::ofstream out(next, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    std::error_code error;
    if (out.good())
        fs::rename(next, file, error);
    return out.good() && !error;
}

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
}
