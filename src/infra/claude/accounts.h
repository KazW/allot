#pragma once

#include "domain/account_source.h"

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QVector>

// Claude accounts, as Omarchy's account switcher keeps them
// (~/.local/state/omarchy/agents/accounts/claude.json). The switcher moves
// new sessions over, and a resumed session can change account part way
// through.
class ClaudeAccounts : public AccountSource {
  public:
    // The plan's current name from a Claude Code profile's oauthAccount:
    // Anthropic's own planDisplayName when the profile has it, else the
    // rate-limit tier in today's names (since Oct 30 2026, Max 20x is
    // "Ultra" and Max 5x is "Max"), else the older label given.
    static QString planName(const QJsonObject &oauthAccount, const QString &fallback = {});

    // Reads the registry; without Omarchy's switcher there is one account,
    // "main", at ClaudePaths::dir(). The registry's `seated` account has its
    // login in ~/.claude, where every session starts, and the primary's
    // waits in a home of its own while another is seated. A registry without
    // `seated` is older: ~/.claude is the primary's.
    [[nodiscard]] Accounts accounts() const override;
    // Claude Code passes its CLAUDE_CONFIG_DIR to hooks and the status line,
    // and Omarchy's launcher pins OMARCHY_AGENT_CLAUDE_HOME (empty for the
    // seated account). With neither, the seated account.
    [[nodiscard]] std::string currentAccount() const override;
    [[nodiscard]] std::string commandLineAccount() const override;
    // From every account's session-env/<session> folder, which Claude Code
    // creates the first time a session runs there.
    // The seated account's folders are flagged, as they belong to whoever was seated.
    [[nodiscard]] std::map<std::string, std::vector<SessionSpan>> sessionSpans() const override;
    [[nodiscard]] std::int64_t primaryParkedAt() const override;

  private:
    // The account a CLAUDE_CONFIG_DIR belongs to.
    [[nodiscard]] static std::string forHome(const Accounts &accounts, const QString &home);
};
