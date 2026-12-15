#include "infra/paths.h"

#include <QDir>

namespace {
QString env(const char *name) { return qEnvironmentVariable(name); }

QString xdg(const char *name, const QString &fallback) {
    const QString value = env(name);
    return value.isEmpty() ? QDir::homePath() + fallback : value;
}
}

namespace Paths {
QString stateDir() {
    return env("ALLOT_STATE_DIR").isEmpty() ? xdg("XDG_STATE_HOME", "/.local/state") + "/allot"
                                            : env("ALLOT_STATE_DIR");
}

QString database() { return stateDir() + "/allot.db"; }

QString hubConnection() { return configDir() + "/hub"; }

QString hubDatabase() { return env("ALLOT_HUB_DB").isEmpty() ? stateDir() + "/hub.db" : env("ALLOT_HUB_DB"); }

QString configDir() {
    return env("ALLOT_CONFIG_DIR").isEmpty() ? xdg("XDG_CONFIG_HOME", "/.config") + "/allot" : env("ALLOT_CONFIG_DIR");
}

QString budgets() { return configDir() + "/budgets.json"; }
}
