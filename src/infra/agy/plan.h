#pragma once

#include "domain/plan_source.h"

#include <QJsonObject>
#include <QString>

// agy's plan, read through `agy usage --json`. The call takes seconds and
// hits the network, so it is made by refresh() (the daemon's job), which
// writes what it got to a cache file of allot's own; readings(), changedAt()
// and scheduleResets() read only that file and stay instant.
//
// A poll that fails (no agy, non-zero exit, a status other than SUCCESS, a
// shape that isn't understood, no groups at all) is "no reading", never 0%
// used: the cache keeps what it had, and the next attempt waits 1, 2, 4 ...
// up to 30 minutes.
class AgyPlan : public PlanSource {
  public:
    // brainDir is watched for activity, which decides how often to poll.
    AgyPlan(QString cachePath, QString brainDir);

    void refresh() const override;
    [[nodiscard]] std::vector<Reading> readings(const std::string &primary) const override;
    [[nodiscard]] std::int64_t changedAt() const override;
    [[nodiscard]] std::map<std::string, std::int64_t> scheduleResets() const override;

    // The window id of a bucket id ("gemini-weekly" is "agy.gemini.weekly");
    // empty for a bucket allot doesn't know.
    static QString windowOf(const QString &bucket);
    // The buckets of an `agy usage --json` answer, as {id: {remaining, reset}};
    // false when the answer is not a successful one with at least one bucket.
    static bool parse(const QByteArray &output, QJsonObject &buckets);

  private:
    [[nodiscard]] QJsonObject load() const;
    void save(const QJsonObject &state) const;
    [[nodiscard]] bool recentActivity(std::int64_t now) const;
    [[nodiscard]] bool due(const QJsonObject &state, std::int64_t now) const;
    [[nodiscard]] static QByteArray run(const QString &binary);

    QString m_cache;
    QString m_brain;
};
