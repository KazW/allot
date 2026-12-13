#include "infra/claude/paths.h"

#include <QDir>
#include <QFileInfo>

namespace {
QString env(const char *name) { return qEnvironmentVariable(name); }

QString xdg(const char *name, const QString &fallback) {
    const QString value = env(name);
    return value.isEmpty() ? QDir::homePath() + fallback : value;
}
}

namespace ClaudePaths {
QString dir() {
    if (!env("ALLOT_CLAUDE_DIR").isEmpty())
        return env("ALLOT_CLAUDE_DIR");
    if (!env("CLAUDE_CONFIG_DIR").isEmpty())
        return env("CLAUDE_CONFIG_DIR");
    return QDir::homePath() + "/.claude";
}

QString seatedHome() {
    if (!env("ALLOT_CLAUDE_DIR").isEmpty())
        return env("ALLOT_CLAUDE_DIR");
    return QDir::homePath() + "/.claude";
}

QString seatedState() {
    if (!env("ALLOT_CLAUDE_DIR").isEmpty())
        return env("ALLOT_CLAUDE_DIR") + "/.claude.json";
    return QDir::homePath() + "/.claude.json";
}

QString parkedPrimaryHome() { return QFileInfo(omarchyAccounts()).path() + "/claude/.primary"; }

QString projects() { return dir() + "/projects"; }
QString settings() { return dir() + "/settings.json"; }

// Claude Code keeps ~/.claude.json beside ~/.claude, or inside the config
// directory when CLAUDE_CONFIG_DIR moves it.
QString state() {
    if (!env("ALLOT_CLAUDE_DIR").isEmpty() || !env("CLAUDE_CONFIG_DIR").isEmpty())
        return dir() + "/.claude.json";
    return QDir::homePath() + "/.claude.json";
}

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
