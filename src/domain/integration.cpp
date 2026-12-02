#include "domain/integration.h"

#include <algorithm>

const SetupPart *SetupStatus::part(const QString &id) const {
    const auto found = std::find_if(parts.cbegin(), parts.cend(), [&id](const SetupPart &p) { return p.id == id; });
    return found != parts.cend() ? &*found : nullptr;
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
