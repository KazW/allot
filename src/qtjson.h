#pragma once

#include "domain/account.h"
#include "domain/fit.h"
#include "domain/integration.h"
#include "qtstd.h"

#include <QJsonObject>
#include <QJsonValue>

// The JSON of the core's plain records. The core builds none itself; until the
// report types are moved out (they still build their own JSON) this is shared
// by them and by the adapters.
inline QJsonObject accountJson(const Account &account) {
    return {{"id", toQt(account.id)},
            {"label", toQt(account.label)},
            {"plan", toQt(account.plan)},
            {"primary", account.primary}};
}

// "connected", and each part's id as a key with whether it is done; for a
// replaceable part also "other<Id>": what is there instead, or null.
inline QJsonObject setupStatusJson(const SetupStatus &status) {
    QJsonObject o{{"connected", status.connected()}};
    for (const SetupPart &p : status.parts) {
        const QString id = toQt(p.id);
        o.insert(id, p.done);
        if (p.replaceable)
            o.insert("other" + id.left(1).toUpper() + id.mid(1),
                     p.other.empty() ? QJsonValue() : QJsonValue(toQt(p.other)));
    }
    return o;
}

inline QJsonObject fitJson(const Fit &fit) {
    QJsonObject per;
    for (const auto &[family, rate] : fit.perUnit)
        per.insert(toQt(family), rate);
    return {{"window", toQt(fit.window)}, {"perUnit", per},   {"intervals", fit.intervals},
            {"outliers", fit.outliers},   {"rmse", fit.rmse}, {"calibrated", fit.calibrated}};
}

inline Fit fitFromJson(const QJsonObject &o) {
    Fit f;
    f.window = toStd(o.value("window").toString());
    const QJsonObject per = o.value("perUnit").toObject();
    for (auto it = per.begin(); it != per.end(); ++it)
        f.perUnit.insert_or_assign(toStd(it.key()), it.value().toDouble());
    f.intervals = o.value("intervals").toInt();
    f.outliers = o.value("outliers").toInt();
    f.rmse = o.value("rmse").toDouble();
    f.calibrated = o.value("calibrated").toBool();
    return f;
}
