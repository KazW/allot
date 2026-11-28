#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QVector>

// Claude accounts, as Omarchy's account switcher keeps them
// (~/.local/state/omarchy/agents/accounts/claude.json). Each account is a
// CLAUDE_CONFIG_DIR; transcripts are shared between them, so a response
// belongs to whichever account its session was running as at the time. The
// switcher moves new sessions over, and a resumed session can change account
// part way through.
struct Account {
    QString id;     // "main", "work"
    QString label;  // "Main", "Work"
    QString home;   // its CLAUDE_CONFIG_DIR
    QString plan;   // "Max 20x"
    bool primary = false;
    [[nodiscard]] QJsonObject toJson() const {
        return {{"id", id}, {"label", label}, {"plan", plan}, {"primary", primary}};
    }
};

class Accounts {
  public:
    // Reads the registry; without Omarchy's switcher there is one account,
    // "main", at Paths::claudeDir().
    static Accounts load();
    // The plan's current name from a Claude Code profile's oauthAccount:
    // Anthropic's own planDisplayName when the profile has it, else the
    // rate-limit tier in today's names (since Oct 30 2026, Max 20x is
    // "Ultra" and Max 5x is "Max"), else the older label given.
    static QString planName(const QJsonObject &oauthAccount, const QString &fallback = {});

    [[nodiscard]] QVector<Account> all() const { return m_accounts; }
    [[nodiscard]] Account get(const QString &id) const;
    [[nodiscard]] QString primary() const;
    // The account new sessions start as.
    [[nodiscard]] QString active() const { return m_active.isEmpty() ? primary() : m_active; }
    // The account a CLAUDE_CONFIG_DIR belongs to.
    [[nodiscard]] QString forHome(const QString &home) const;
    // The account this process runs as: Claude Code passes its
    // CLAUDE_CONFIG_DIR to hooks and the status line, and Omarchy's launcher
    // pins OMARCHY_AGENT_CLAUDE_HOME (empty for the primary account).
    [[nodiscard]] QString current() const;
    // For a person at the command line or in the window: the session's
    // account inside Claude Code, otherwise the one new sessions start as.
    [[nodiscard]] QString forCommandLine() const;

    // When each session started running as each account: from every
    // account's session-env/<session> folder, which Claude Code creates the
    // first time a session runs there.
    struct Span {
        qint64 since;
        QString account;
    };
    [[nodiscard]] QHash<QString, QVector<Span>> sessionSpans() const;
    // The account of a response at ts in a session, given its spans.
    static QString attribute(const QVector<Span> &spans, qint64 ts, const QString &fallback);

  private:
    QVector<Account> m_accounts;
    QString m_active;
};
