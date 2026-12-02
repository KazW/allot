#include "domain/report.h"
#include "qtjson.h"

#include <QDateTime>
#include <QJsonArray>
#include <algorithm>
#include <cmath>
#include <cstdint>

QString WindowState::reserveState() const {
    if (reserve < 0 || current < 0)
        return "none";
    if (current >= reserveLine())
        return "reached";
    return current >= reserveLine() - ReserveWarning ? "near" : "ok";
}

QString WindowUsage::budgetState() const {
    if (budget < 0 || percent < 0)
        return "none";
    if (percent >= budget)
        return "over";
    return percent >= 0.8 * budget ? "near" : "ok";
}

QString WindowUsage::state() const {
    if (reserve == "reached")
        return "over";
    const QString state = budgetState();
    return reserve == "near" && (state == "none" || state == "ok") ? "near" : state;
}

QString ProjectUsage::state() const {
    const QStringList order{"none", "ok", "near", "over"};
    QString worst = "none";
    for (const WindowUsage &u : windows)
        if (order.indexOf(u.state()) > order.indexOf(worst))
            worst = u.state();
    return worst;
}

double ProjectUsage::remaining() const {
    double remaining = -1;
    const auto take = [&](double left) { remaining = remaining < 0 ? left : std::min(remaining, left); };
    for (const WindowUsage &u : windows) {
        if (u.budget >= 0 && u.percent >= 0)
            take(std::max(0.0, u.budget - u.percent));
        if (u.reserveRoom >= 0)
            take(u.reserveRoom);
    }
    return remaining;
}

namespace {
// A budget worth showing the window for: one set for it, or one it follows
// when the window is available (a followed budget on a window the plan hasn't
// reported, or reports at 0% on a plan that dropped it, would only add a
// column of dashes).
bool budgeted(const WindowUsage &u, const WindowState &window) {
    return u.budget >= 0 && (u.budgetFollows.isEmpty() || window.available());
}
}

bool ProjectUsage::lists(const WindowState &window) const {
    const WindowUsage u = usage(toQt(window.spec.id));
    if (window.spec.primary || budgeted(u, window))
        return true;
    return window.spec.modelFilter.empty() ? window.shown() : u.tokens.total() > 0;
}

bool ProjectUsage::listsCompactly(const WindowState &window) const {
    const WindowUsage u = usage(toQt(window.spec.id));
    if (window.spec.primary || budgeted(u, window))
        return true;
    return window.spec.modelFilter.empty() && window.shown();
}

const WindowState *Report::window(const QString &id) const {
    const auto found =
        std::find_if(windows.cbegin(), windows.cend(), [&id](const WindowState &w) { return w.spec.id == id; });
    return found != windows.cend() ? &*found : nullptr;
}

const WindowState &Report::primary() const {
    const auto found =
        std::find_if(windows.cbegin(), windows.cend(), [](const WindowState &w) { return w.spec.primary; });
    return found != windows.cend() ? *found : windows.first();
}

bool Report::active(const ProjectUsage &p) const {
    if (p.usage(toQt(primary().spec.id)).tokens.total() > 0)
        return true;
    // A default budget lists no one: it holds every project, used or not.
    return std::any_of(p.windows.begin(), p.windows.end(),
                       [](const WindowUsage &u) { return u.budget >= 0 && !u.budgetDefault; });
}

QVector<const WindowState *> Report::shownWindows() const {
    QVector<const WindowState *> shown;
    for (const WindowState &w : windows)
        if (w.spec.primary || w.shown())
            shown.append(&w);
    return shown;
}

namespace {
// What QDir::cleanPath does, without the file-system header: separators
// collapsed, "." dropped, ".." resolved where there is a folder to leave (a
// leading one stays, as in Qt), no trailing slash.
QString cleanPath(const QString &path) {
    if (path.isEmpty())
        return path;
    const bool absolute = path.startsWith('/');
    QStringList parts;
    const auto partList = path.split('/', Qt::SkipEmptyParts);
    for (const QString &part : partList) {
        if (part == ".")
            continue;
        if (part == ".." && !parts.isEmpty() && parts.last() != "..")
            parts.removeLast();
        else
            parts.append(part);
    }
    const QString joined = parts.join('/');
    if (absolute)
        return "/" + joined;
    return joined.isEmpty() ? QStringLiteral(".") : joined;
}
}

const ProjectUsage *Report::find(const QString &directory) const {
    const QString dir = cleanPath(directory);
    const ProjectUsage *best = nullptr;
    qsizetype bestLength = -1;
    const auto consider = [&](const QString &path, const ProjectUsage &p) {
        if ((dir == path || dir.startsWith(path + "/")) && path.size() > bestLength) {
            best = &p;
            bestLength = path.size();
        }
    };
    for (const auto &p : projects)
        consider(p.path, p);
    // A merged path is no project of its own any more: the longest match
    // among all paths wins, and a merged one answers with its target.
    for (auto it = merges.begin(); it != merges.end(); ++it)
        for (const auto &p : projects)
            if (p.path == it.value())
                consider(it.key(), p);
    return best;
}

namespace {
QJsonObject tokensJson(const Tokens &t) {
    return {{"input", static_cast<long long>(t.input)},
            {"output", static_cast<long long>(t.output)},
            {"cacheWrite5m", static_cast<long long>(t.cacheWrite5m)},
            {"cacheWrite1h", static_cast<long long>(t.cacheWrite1h)},
            {"cacheRead", static_cast<long long>(t.cacheRead)},
            {"total", static_cast<long long>(t.total())}};
}

QJsonValue maybe(double value) { return value < 0 ? QJsonValue() : QJsonValue(std::round(value * 100) / 100); }

QJsonObject usageJson(const WindowUsage &u) {
    return {
        {"percent", maybe(u.percent)},
        {"budget", maybe(u.budget)},
        {"budgetSource", u.budget < 0 ? QJsonValue() : QJsonValue(u.budgetFollows.isEmpty() ? "explicit" : "follows")},
        {"budgetFollows", u.budgetFollows.isEmpty() ? QJsonValue() : QJsonValue(u.budgetFollows)},
        {"budgetKind", u.budget < 0 ? QJsonValue() : QJsonValue(u.budgetDefault ? "default" : "own")},
        {"reserve", u.reserve.isEmpty() ? QJsonValue() : QJsonValue(u.reserve)},
        {"reserveRoom", maybe(u.reserveRoom)},
        {"state", u.state()},
        {"tokens", tokensJson(u.tokens)}};
}

QString iso(std::int64_t ms) {
    return ms > 0 ? QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODate) : QString();
}
}

QJsonObject Report::projectJson(const ProjectUsage &p) const {
    QJsonObject models;
    for (auto it = p.primaryByModel.begin(); it != p.primaryByModel.end(); ++it)
        models.insert(it.key(), tokensJson(it.value()));
    QJsonObject o{{"path", p.path},
                  {"name", p.name},
                  {"renamed", p.renamed},
                  {"reserveUser", p.reserveUser},
                  {"merged", QJsonArray::fromStringList(p.merged)},
                  {"state", p.state()},
                  {"lastActive", iso(p.lastActive)},
                  {"byModel", models},
                  {"allTime", tokensJson(p.total)}};
    if (!windows.isEmpty())
        o.insert(toQt(primary().spec.id) + "ByModel", models);
    for (auto it = p.windows.begin(); it != p.windows.end(); ++it)
        o.insert(it.key(), usageJson(it.value()));
    return o;
}

QJsonObject Report::windowJson(const WindowState &w) {
    return {{"known", w.known},
            {"shown", w.shown()},
            {"percent", maybe(w.current)},
            {"lastReading", maybe(w.reading)},
            {"lastReadingAt", iso(w.readingAt)},
            {"start", iso(w.start)},
            {"resetsAt", iso(w.resetsAt)},
            {"local", maybe(w.local)},
            {"elsewhere", maybe(w.elsewhere)},
            {"reserve", maybe(w.reserve)},
            {"reserveFollows", w.reserveFollows.isEmpty() ? QJsonValue() : QJsonValue(w.reserveFollows)},
            {"reserveState", w.reserveState()},
            {"calibration", QJsonObject{{"calibrated", w.fit.calibrated},
                                        {"steps", w.fit.intervals},
                                        {"stepsFromElsewhere", w.fit.outliers},
                                        {"error", std::round(w.fit.rmse * 100) / 100}}}};
}

QJsonObject Report::windowsJson() const {
    QJsonObject o;
    QJsonArray list;
    for (const WindowState &w : windows) {
        o.insert(toQt(w.spec.id), windowJson(w));
        list.append(QJsonObject{{"id", toQt(w.spec.id)},
                                {"label", toQt(w.spec.label)},
                                {"shortLabel", toQt(w.spec.shortLabel)},
                                {"budgetName", toQt(w.spec.budgetName)},
                                {"primary", w.spec.primary},
                                {"listed", w.spec.primary || w.shown()}});
    }
    o.insert("windows", list);
    return o;
}

QJsonObject Report::toJson() const {
    QJsonArray list;
    for (const auto &p : projects)
        list.append(projectJson(p));
    QJsonObject o = windowsJson();
    o.insert("generatedAt", iso(now));
    o.insert("account", accountJson(account));
    o.insert("projects", list);
    return o;
}
