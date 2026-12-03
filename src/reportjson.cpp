#include "reportjson.h"

#include "qtjson.h"
#include "qtstd.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonValue>
#include <cmath>
#include <cstdint>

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
        {"budgetSource", u.budget < 0 ? QJsonValue() : QJsonValue(u.budgetFollows.empty() ? "explicit" : "follows")},
        {"budgetFollows", u.budgetFollows.empty() ? QJsonValue() : QJsonValue(toQt(u.budgetFollows))},
        {"budgetKind", u.budget < 0 ? QJsonValue() : QJsonValue(u.budgetDefault ? "default" : "own")},
        {"reserve", u.reserve.empty() ? QJsonValue() : QJsonValue(toQt(u.reserve))},
        {"reserveRoom", maybe(u.reserveRoom)},
        {"state", toQt(u.state())},
        {"tokens", tokensJson(u.tokens)}};
}

QString iso(std::int64_t ms) {
    return ms > 0 ? QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODate) : QString();
}
}

QJsonObject projectJson(const Report &report, const ProjectUsage &p) {
    QJsonObject models;
    for (const auto &[model, tokens] : p.primaryByModel)
        models.insert(toQt(model), tokensJson(tokens));
    QJsonArray merged;
    for (const std::string &path : p.merged)
        merged.append(toQt(path));
    QJsonObject o{{"path", toQt(p.path)},
                  {"name", toQt(p.name)},
                  {"renamed", p.renamed},
                  {"reserveUser", p.reserveUser},
                  {"merged", merged},
                  {"state", toQt(p.state())},
                  {"lastActive", iso(p.lastActive)},
                  {"byModel", models},
                  {"allTime", tokensJson(p.total)}};
    if (!report.windows.empty())
        o.insert(toQt(report.primary().spec.id) + "ByModel", models);
    for (const auto &[id, usage] : p.windows)
        o.insert(toQt(id), usageJson(usage));
    return o;
}

QJsonObject windowJson(const WindowState &w) {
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
            {"reserveFollows", w.reserveFollows.empty() ? QJsonValue() : QJsonValue(toQt(w.reserveFollows))},
            {"reserveState", toQt(w.reserveState())},
            {"calibration", QJsonObject{{"calibrated", w.fit.calibrated},
                                        {"steps", w.fit.intervals},
                                        {"stepsFromElsewhere", w.fit.outliers},
                                        {"error", std::round(w.fit.rmse * 100) / 100}}}};
}

QJsonObject windowsJson(const Report &report) {
    QJsonObject o{{"provider", toQt(report.provider)}};
    QJsonArray list;
    for (const WindowState &w : report.windows) {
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

QJsonObject reportJson(const Report &report) {
    QJsonArray list;
    for (const auto &p : report.projects)
        list.append(projectJson(report, p));
    QJsonObject o = windowsJson(report);
    o.insert("generatedAt", iso(report.now));
    o.insert("account", accountJson(report.account));
    o.insert("projects", list);
    return o;
}

QJsonObject weekReportJson(const WeekReport &week) {
    QJsonArray list;
    for (const WeekProject &p : week.projects) {
        QJsonObject models;
        for (const auto &[model, tokens] : p.byModel)
            models.insert(toQt(model), tokensJson(tokens));
        QJsonArray merged;
        for (const std::string &path : p.merged)
            merged.append(toQt(path));
        list.append(QJsonObject{{"path", toQt(p.path)},
                                {"name", toQt(p.name)},
                                {"merged", merged},
                                {"percent", maybe(p.percent)},
                                {"tokenShare", maybe(p.tokenShare)},
                                {"tokens", tokensJson(p.tokens)},
                                {"byModel", models}});
    }
    const auto weekIso = [](std::int64_t ms) {
        return QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODate);
    };
    QJsonObject o{{"provider", toQt(week.provider)},
                  {"account", accountJson(week.account)},
                  {"window", toQt(week.window.id)},
                  {"label", toQt(week.window.label)},
                  {"offset", week.offset},
                  {"start", weekIso(week.start)},
                  {"end", weekIso(week.end)},
                  {"hasEarlier", week.hasEarlier},
                  {"known", week.known},
                  {"calibrated", week.calibrated},
                  {"percent", maybe(week.percent)},
                  {"local", maybe(week.local)},
                  {"elsewhere", maybe(week.elsewhere)},
                  {"tokens", tokensJson(week.tokens)},
                  {"projects", list}};
    // Said in words too, for a reader that doesn't look at "known".
    o.insert("note", week.known
                         ? QJsonValue("Usage only: budgets have no history.")
                         : QJsonValue("The plan's percentage isn't known for this week (no readings of it), so "
                                      "projects show their share of the week's tokens. Budgets have no history."));
    return o;
}
