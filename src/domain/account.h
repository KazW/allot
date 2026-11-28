#pragma once

#include <QJsonObject>
#include <QString>

// One Claude account, as Omarchy's account switcher keeps it. Each account
// is a CLAUDE_CONFIG_DIR; transcripts are shared between them, so a response
// belongs to whichever account its session was running as at the time.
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
