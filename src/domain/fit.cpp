#include "domain/fit.h"

#include "domain/usage.h"
#include "qtstd.h"

#include <QJsonObject>

double Fit::percentFor(const QString &family, double units, const Prices &prices) const {
    if (perUnit.contains(family))
        return perUnit.value(family) * units;
    // A family the fit hasn't seen is scaled from the ones it has by API price.
    double ratio = 0;
    double weight = 0;
    for (auto it = perUnit.begin(); it != perUnit.end(); ++it) {
        ratio += it.value() / prices.of(toStd(it.key()));
        weight += 1;
    }
    return (weight > 0 ? ratio / weight : 0) * prices.of(toStd(family)) * units;
}

QJsonObject Fit::toJson() const {
    QJsonObject per;
    for (auto it = perUnit.begin(); it != perUnit.end(); ++it)
        per.insert(it.key(), it.value());
    return {{"window", window},     {"perUnit", per}, {"intervals", intervals},
            {"outliers", outliers}, {"rmse", rmse},   {"calibrated", calibrated}};
}

Fit Fit::fromJson(const QJsonObject &o) {
    Fit f;
    f.window = o.value("window").toString();
    const QJsonObject per = o.value("perUnit").toObject();
    for (auto it = per.begin(); it != per.end(); ++it)
        f.perUnit.insert(it.key(), it.value().toDouble());
    f.intervals = o.value("intervals").toInt();
    f.outliers = o.value("outliers").toInt();
    f.rmse = o.value("rmse").toDouble();
    f.calibrated = o.value("calibrated").toBool();
    return f;
}
