#include "infra/agy/plan.h"

#include "infra/agy/accounts.h"
#include "infra/agy/paths.h"
#include "infra/time.h"
#include "qtstd.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSaveFile>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {
constexpr std::int64_t Minute = 60LL * 1000;
constexpr std::int64_t Busy = 10 * Minute;       // a conversation this recent counts as activity
constexpr std::int64_t BusyEvery = Minute;       // how often to poll while there is activity
constexpr std::int64_t IdleEvery = 30 * Minute;  // and otherwise
constexpr std::int64_t GiveUpAfter = 30 * Minute;
constexpr int CallTimeoutMs = 15000;
// The answer is outside data: past these it is not a plan allot understands.
constexpr qsizetype MaxAnswer = qsizetype{1024} * 1024;
constexpr qsizetype MaxGroups = 16;
constexpr qsizetype MaxBuckets = 32;
constexpr int MaxConversations = 2000;

std::int64_t number(const QJsonObject &o, const char *key) {
    return static_cast<std::int64_t>(o.value(QLatin1String(key)).toDouble());
}
}

AgyPlan::AgyPlan(QString cachePath, QString brainDir) : m_cache(std::move(cachePath)), m_brain(std::move(brainDir)) {}

QString AgyPlan::windowOf(const QString &bucket) {
    static const QMap<QString, QString> windows{{"gemini-weekly", "agy.gemini.weekly"},
                                                {"gemini-5h", "agy.gemini.5h"},
                                                {"3p-weekly", "agy.other.weekly"},
                                                {"3p-5h", "agy.other.5h"}};
    return windows.value(bucket);
}

bool AgyPlan::parse(const QByteArray &output, QJsonObject &buckets) {
    if (output.size() > MaxAnswer)
        return false;
    const QJsonObject root = QJsonDocument::fromJson(output).object();
    if (root.value("status").toString() != "SUCCESS")
        return false;
    const QJsonArray groups = root.value("command").toObject().value("data").toObject().value("groups").toArray();
    QJsonObject found;
    for (qsizetype g = 0; g < std::min(groups.size(), MaxGroups); ++g) {
        const QJsonArray list = groups.at(g).toObject().value("buckets").toArray();
        for (qsizetype i = 0; i < std::min(list.size(), MaxBuckets); ++i) {
            const QJsonObject bucket = list.at(i).toObject();
            const QString id = bucket.value("id").toString();
            const QJsonValue remaining = bucket.value("remaining_fraction");
            if (windowOf(id).isEmpty() || !remaining.isDouble() || !std::isfinite(remaining.toDouble()))
                continue;
            // The epoch is a group that has never been used: no window runs.
            found.insert(id, QJsonObject{{"remaining", remaining.toDouble()},
                                         {"reset", static_cast<double>(Times::parse(bucket.value("reset_time")))}});
        }
    }
    buckets = found;
    return !found.isEmpty();
}

QJsonObject AgyPlan::load() const {
    QFile file(m_cache);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

void AgyPlan::save(const QJsonObject &state) const {
    if (!QDir().mkpath(QFileInfo(m_cache).absolutePath()))
        return;
    QSaveFile file(m_cache);
    if (file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(state).toJson(QJsonDocument::Compact)) >= 0)
        static_cast<void>(file.commit());  // a cache that can't be written is polled again, nothing more
}

bool AgyPlan::recentActivity(std::int64_t now) const {
    QDirIterator conversations(m_brain, QDir::Dirs | QDir::NoDotAndDotDot);
    // A long history is not walked to its end: past the bound, assume activity.
    for (int seen = 0; conversations.hasNext(); ++seen) {
        if (seen >= MaxConversations)
            return true;
        const QFileInfo transcript(conversations.next() + "/.system_generated/logs/transcript.jsonl");
        if (transcript.isFile() && now - transcript.lastModified().toMSecsSinceEpoch() < Busy)
            return true;
    }
    return false;
}

bool AgyPlan::due(const QJsonObject &state, std::int64_t now) const {
    if (now < number(state, "nextAttemptAt"))
        return false;
    const std::int64_t fetched = number(state, "fetchedAt");
    return fetched <= 0 || now - fetched >= (recentActivity(now) ? BusyEvery : IdleEvery);
}

// No shell: the binary and its two arguments. Empty on any failure.
QByteArray AgyPlan::run(const QString &binary) {
    QProcess process;
    process.setStandardInputFile(QProcess::nullDevice());
    process.start(binary, {"usage", "--json"});
    if (!process.waitForStarted(5000))
        return {};
    if (!process.waitForFinished(CallTimeoutMs)) {
        process.kill();
        static_cast<void>(process.waitForFinished(2000));
        return {};
    }
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0 ? process.readAllStandardOutput()
                                                                                   : QByteArray();
}

void AgyPlan::refresh() const {
    const QString binary = AgyPaths::binary();
    if (binary.isEmpty())
        return;  // never poll when agy is not installed
    QJsonObject state = load();
    if (!due(state, QDateTime::currentMSecsSinceEpoch()))
        return;
    QJsonObject buckets;
    const bool ok = parse(run(binary), buckets);
    const std::int64_t now = QDateTime::currentMSecsSinceEpoch();
    state.insert("attemptAt", static_cast<double>(now));
    if (!ok) {
        const int failures = state.value("failures").toInt() + 1;
        state.insert("failures", failures);
        std::int64_t wait = Minute;
        for (int i = 1; i < failures && wait < GiveUpAfter; ++i)
            wait *= 2;  // 1, 2, 4 ... minutes
        wait = std::min(wait, GiveUpAfter);
        state.insert("nextAttemptAt", static_cast<double>(now + wait));
        save(state);
        return;
    }
    // The last reset a bucket had stays known after its window ends.
    QJsonObject last = state.value("lastReset").toObject();
    for (auto it = buckets.constBegin(); it != buckets.constEnd(); ++it)
        if (number(it.value().toObject(), "reset") > 0)
            last.insert(it.key(), it.value().toObject().value("reset"));
    state.insert("buckets", buckets);
    state.insert("lastReset", last);
    state.insert("fetchedAt", static_cast<double>(now));
    state.insert("failures", 0);
    state.insert("nextAttemptAt", 0);
    save(state);
}

std::vector<Reading> AgyPlan::readings(const std::string & /*primary*/) const {
    const QJsonObject state = load();
    const std::int64_t fetched = number(state, "fetchedAt");
    std::vector<Reading> readings;
    if (fetched <= 0)
        return readings;
    const QJsonObject buckets = state.value("buckets").toObject();
    for (auto it = buckets.constBegin(); it != buckets.constEnd(); ++it) {
        const QString window = windowOf(it.key());
        const QJsonObject bucket = it.value().toObject();
        if (window.isEmpty())
            continue;
        // A window that isn't running (no reset, or the epoch) is still read:
        // its group is untouched, all of it left, so the fleet sees it.
        const std::int64_t reset = std::max<std::int64_t>(0, number(bucket, "reset"));
        const double used = std::clamp((1.0 - bucket.value("remaining").toDouble(1.0)) * 100.0, 0.0, 100.0);
        readings.push_back({fetched, toStd(window), used, reset, "agy-usage", {}, AgyAccounts::Id, {}});
    }
    return readings;
}

std::int64_t AgyPlan::changedAt() const { return number(load(), "fetchedAt"); }

std::map<std::string, std::int64_t> AgyPlan::scheduleResets() const {
    // The primary window's last known reset; it may be in the past.
    const std::int64_t reset = number(load().value("lastReset").toObject(), "gemini-weekly");
    return reset > 0 ? std::map<std::string, std::int64_t>{{AgyAccounts::Id, reset}}
                     : std::map<std::string, std::int64_t>{};
}
