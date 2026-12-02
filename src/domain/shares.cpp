#include "domain/shares.h"

QJsonObject WindowShares::toJson() const {
    QJsonObject out;
    for (auto it = projects.begin(); it != projects.end(); ++it) {
        QJsonObject counted;
        for (auto c = it->counted.begin(); c != it->counted.end(); ++c)
            counted.insert(c.key(), c.value());
        out.insert(it.key(), QJsonObject{{"percent", it->percent}, {"counted", counted}});
    }
    return {{"start", static_cast<double>(start)}, {"projects", out}};
}

WindowShares WindowShares::fromJson(const QJsonObject &o) {
    WindowShares shares;
    shares.start = static_cast<qint64>(o.value("start").toDouble());
    const QJsonObject projects = o.value("projects").toObject();
    for (auto it = projects.begin(); it != projects.end(); ++it) {
        ProjectShare share;
        share.percent = it.value().toObject().value("percent").toDouble();
        const QJsonObject counted = it.value().toObject().value("counted").toObject();
        for (auto c = counted.begin(); c != counted.end(); ++c)
            share.counted.insert(c.key(), c.value().toDouble());
        shares.projects.insert(it.key(), share);
    }
    return shares;
}
