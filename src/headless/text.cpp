#include "headless/text.h"

#include "infra/plain/json.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {
// What QString::leftJustified does: pads to `width`, never cuts.
std::string padded(std::string text, std::size_t width) {
    if (text.size() < width)
        text.append(width - text.size(), ' ');
    return text;
}

// A percent to one decimal, or a dash when the hub has none.
std::string percentText(Plain::JsonValue percent) {
    if (!percent.isNumber())
        return "–";
    std::array<char, 400> text{};  // more than a double's digits in fixed notation
    char *const first = text.data();
    char *const last = std::next(first, static_cast<std::ptrdiff_t>(text.size()));
    const auto [end, error] = std::to_chars(first, last, percent.number(), std::chars_format::fixed, 1);
    if (error != std::errc())
        return "–";
    return std::string(first, end) + "%";
}

const char *boolText(bool value) { return value ? "true" : "false"; }

// A pool of more than one window lists each under it, its percent in the
// pool's column, so an untouched window beside a tight one shows too.
std::string poolWindowsText(Plain::JsonValue windows) {
    std::string text;
    int count = 0;
    for (Plain::JsonValue w = windows.first(); w.exists(); w = w.next()) {
        text += "    " + padded(w["window"].text(), 18);
        ++count;
        if (w["tokens"].isNumber()) {
            text += std::to_string(w["tokens"].integer()) + " tokens";
            text += w["estimated"].isTrue() ? ", about " + percentText(w["remaining"]) + " left\n" : "\n";
            continue;
        }
        text += percentText(w["remaining"]) + " left";
        text += w["active"].isTrue() ? "\n" : "  idle\n";
    }
    return count > 1 ? text : std::string();
}

// "limited since T until T".
std::string limitText(Plain::JsonValue pool) {
    return "limited since " + Headless::isoTime(pool["limitedAt"].integer()) + " until "
           + Headless::isoTime(pool["retryAt"].integer());
}

// Whether a pool's headroom is a guess from a token cap: its windows are.
bool isEstimated(Plain::JsonValue pool) {
    for (Plain::JsonValue w = pool["windows"].first(); w.exists(); w = w.next())
        if (w["estimated"].isTrue())
            return true;
    return false;
}

// What a pool's headroom is of: its limit, its tightest window, or nothing known.
std::string headroomSource(Plain::JsonValue pool) {
    if (pool["limited"].isTrue())
        return limitText(pool);
    const std::string tightest = pool["tightest"].text();
    if (tightest.empty())
        return "not reported";
    return isEstimated(pool) ? tightest + ", estimated" : tightest;
}

// The recent use, and the limit, of an account whose plan reports no percentages.
std::string tokenPoolText(Plain::JsonValue pool) {
    std::string text;
    for (Plain::JsonValue w = pool["windows"].first(); w.exists(); w = w.next()) {
        text += "  " + padded(w["label"].text(), 14) + std::to_string(w["tokens"].integer()) + " tokens";
        text += w["estimated"].isTrue() ? ", about " + percentText(w["percent"]) + " used (estimated)\n" : "\n";
    }
    if (pool["limited"].isTrue())
        text += "  " + limitText(pool) + "\n";
    return text;
}
}  // namespace

namespace Headless {
std::string isoTime(std::int64_t ms) {
    const auto seconds = static_cast<std::time_t>(ms / 1000);
    std::tm utc{};
    if (gmtime_r(&seconds, &utc) == nullptr)
        return {};
    std::array<char, 32> text{};
    const std::size_t length = std::strftime(text.data(), text.size(), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return {text.data(), length};
}

std::string statusText(std::string_view payload, bool all) {
    const Plain::Json json(payload);
    const Plain::JsonValue status = json.root();
    std::string text;
    std::string primary;
    const Plain::JsonValue first = status["windows"].first();
    for (Plain::JsonValue window = first; window.exists(); window = window.next()) {
        const std::string id = window["id"].text();
        if (window["primary"].isTrue())
            primary = id;
        text += "  " + padded(window["label"].text(), 14) + percentText(status[id]["percent"]) + "\n";
    }
    if (first.exists()) {
        if (!all)
            return text;
        text += '\n';
    }
    if (status["pool"].exists())
        text += tokenPoolText(status["pool"]);
    for (Plain::JsonValue project = status["projects"].first(); project.exists(); project = project.next()) {
        text += "  " + padded(project["path"].text(), 30);
        if (first.exists())
            text += percentText(project[primary]["percent"]) + "\n";
        else
            text += std::to_string(project["allTime"]["total"].integer()) + " tokens\n";
    }
    return text;
}

std::string poolsText(std::string_view payload) {
    const Plain::Json json(payload);
    const std::string recommended = json.root()["recommended"].text();
    std::string text;
    for (Plain::JsonValue pool = json.root()["pools"].first(); pool.exists(); pool = pool.next()) {
        const std::string id = pool["id"].text();
        text += id == recommended ? "* " : "  ";
        text += padded(id + " ", 20) + percentText(pool["headroom"]);
        text += " left (" + headroomSource(pool) + ")";
        text += pool["fresh"].isTrue() ? "\n" : "  stale\n";
        text += poolWindowsText(pool["windows"]);
    }
    if (text.empty())
        text = "No pools yet: nothing has pushed a reading that names its account.\n";
    return text;
}

std::string bannerText(const std::string &what, bool stale, std::int64_t fetchedAt, const std::string &reason) {
    std::string text = "Fleet: " + what + "\n";
    if (stale)
        text += "Stale: the hub can't be reached (" + reason + "); as it was at " + isoTime(fetchedAt) + "\n";
    return text;
}

std::string withFreshness(std::string_view object, bool stale, std::int64_t fetchedAt, const std::string &reason) {
    const std::size_t open = object.find('{');
    const std::size_t close = object.rfind('}');
    if (open == std::string_view::npos || close == std::string_view::npos || close < open)
        return std::string(object);
    // Added last, so that of two members of one name these count.
    const std::string_view inside = object.substr(open + 1, close - open - 1);
    std::string json(object.substr(0, close));
    if (inside.find_first_not_of(" \t\r\n") != std::string_view::npos)
        json += ',';
    json += R"("fleet":true,"stale":)";
    json += boolText(stale);
    json += R"(,"fetchedAt":)" + Plain::jsonString(isoTime(fetchedAt));
    if (stale)
        json += R"(,"staleReason":)" + Plain::jsonString(reason);
    json += object.substr(close);
    return json;
}

std::string accountsJson(const std::vector<std::string> &accounts, const std::string &active) {
    std::string json = R"({"accounts":[)";
    for (const std::string &id : accounts) {
        const std::string name = Plain::jsonString(id);
        json += json.back() == '[' ? "{" : ",{";
        json += R"("id":)" + name;
        json += R"(,"label":)" + name;
        json += R"(,"name":)" + name;
        json += R"(,"plan":"","primary":false,"active":)";
        json += boolText(id == active);
        json += '}';
    }
    json += R"(],"active":)" + Plain::jsonString(active);
    return json + '}';
}

std::string errorJson(const std::string &message) {
    return R"({"ok":false,"error":)" + Plain::jsonString(message) + '}';
}
}
