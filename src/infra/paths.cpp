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
QString claudeDir() {
    if (!env("ALLOT_CLAUDE_DIR").isEmpty())
        return env("ALLOT_CLAUDE_DIR");
    if (!env("CLAUDE_CONFIG_DIR").isEmpty())
        return env("CLAUDE_CONFIG_DIR");
    return QDir::homePath() + "/.claude";
}

QString claudeProjects() { return claudeDir() + "/projects"; }
QString claudeSettings() { return claudeDir() + "/settings.json"; }

// Claude Code keeps ~/.claude.json beside ~/.claude, or inside the config
// directory when CLAUDE_CONFIG_DIR moves it.
QString claudeState() {
    if (!env("ALLOT_CLAUDE_DIR").isEmpty() || !env("CLAUDE_CONFIG_DIR").isEmpty())
        return claudeDir() + "/.claude.json";
    return QDir::homePath() + "/.claude.json";
}

QString stateDir() {
    return env("ALLOT_STATE_DIR").isEmpty() ? xdg("XDG_STATE_HOME", "/.local/state") + "/allot"
                                            : env("ALLOT_STATE_DIR");
}

QString database() { return stateDir() + "/allot.db"; }

QString configDir() {
    return env("ALLOT_CONFIG_DIR").isEmpty() ? xdg("XDG_CONFIG_HOME", "/.config") + "/allot" : env("ALLOT_CONFIG_DIR");
}

QString budgets() { return configDir() + "/budgets.json"; }

QString omarchyUsage() {
    if (!env("ALLOT_OMARCHY_USAGE").isEmpty())
        return env("ALLOT_OMARCHY_USAGE");
    return xdg("XDG_STATE_HOME", "/.local/state") + "/omarchy/agents/usage/claude.json";
}

QString omarchyAccounts() {
    if (!env("ALLOT_ACCOUNTS").isEmpty())
        return env("ALLOT_ACCOUNTS");
    return xdg("XDG_STATE_HOME", "/.local/state") + "/omarchy/agents/accounts/claude.json";
}
}
