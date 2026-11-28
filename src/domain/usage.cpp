#include "domain/usage.h"

Tokens &Tokens::operator+=(const Tokens &other) {
    input += other.input;
    output += other.output;
    cacheWrite5m += other.cacheWrite5m;
    cacheWrite1h += other.cacheWrite1h;
    cacheRead += other.cacheRead;
    return *this;
}

double Tokens::units() const {
    return static_cast<double>(input) + (5.0 * static_cast<double>(output)) + (1.25 * static_cast<double>(cacheWrite5m))
           + (2.0 * static_cast<double>(cacheWrite1h)) + (0.1 * static_cast<double>(cacheRead));
}

QString modelFamily(const QString &model, const QString &speed) {
    const QString m = model.toLower();
    QString family = "other";
    for (const char *name : {"fable", "opus", "sonnet", "haiku"}) {
        if (m.contains(QLatin1String(name))) {
            family = QLatin1String(name);
            break;
        }
    }
    return speed == QLatin1String("fast") ? family + "-fast" : family;
}

double priorPrice(const QString &family) {
    const bool fast = family.endsWith("-fast");
    const QString base = fast ? family.chopped(5) : family;
    double price = 3.0;
    if (base == "opus" || base == "fable")
        price = 5.0;
    else if (base == "haiku")
        price = 1.0;
    return fast ? price * 6.0 : price;
}
