#include "infra/plain/pushstate.h"

#include "infra/plain/files.h"
#include "infra/plain/json.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <string>
#include <system_error>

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
}
