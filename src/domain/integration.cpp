#include "domain/integration.h"

#include <algorithm>

const SetupPart *SetupStatus::part(const QString &id) const {
    for (const SetupPart &p : parts)
        if (p.id == id)
            return &p;
    return nullptr;
}

bool SetupStatus::connected() const {
    return !parts.isEmpty() && std::all_of(parts.begin(), parts.end(), [](const SetupPart &p) { return p.done; });
}

QJsonObject SetupStatus::toJson() const {
    QJsonObject o{{"connected", connected()}};
    for (const SetupPart &p : parts) {
        o.insert(p.id, p.done);
        if (p.replaceable)
            o.insert("other" + p.id.left(1).toUpper() + p.id.mid(1),
                     p.other.isEmpty() ? QJsonValue() : QJsonValue(p.other));
    }
    return o;
}
