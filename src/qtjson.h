#pragma once

#include "domain/account.h"
#include "qtstd.h"

#include <QJsonObject>

// The JSON of the core's plain records. The core builds none itself; until the
// report types are moved out (they still build their own JSON) this is shared
// by them and by the adapters.
inline QJsonObject accountJson(const Account &account) {
    return {{"id", toQt(account.id)},
            {"label", toQt(account.label)},
            {"plan", toQt(account.plan)},
            {"primary", account.primary}};
}
