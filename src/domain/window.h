#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cstdint>

// One limit window a plan has: how long it is, how it resets, and what to call
// it. A provider declares its windows; nothing else knows which exist.
//
// The id is the key everywhere a window is stored or printed: budgets.json,
// readings, the report's JSON. Ids are shared by every provider, so a provider
// that isn't the first prefixes them with its own id ("codex.weekly") to keep
// the budgets of two providers apart.
struct WindowSpec {
    // How a window starts over.
    enum class Reset : std::uint8_t {
        Scheduled,  // on a fixed schedule: the next window begins the moment the last one ends
        OnUse       // with the next response: after it ends there is no window until something is sent
    };
    // When a window is worth showing.
    enum class Show : std::uint8_t {
        Always,
        WhenRead,  // once a reading of it exists
        WhenUsed   // once a reading of it is above 0%
    };

    QString id;               // "weekly"
    QString label;            // how lists and sentences name it: "weekly"
    QString shortLabel;       // for narrow places, such as a status line: "wk"
    QString title;            // how a sentence names it when the label would read wrong ("Codex"); empty: the label
    QString limitName;        // "weekly" in "40% of the plan's weekly limit used"
    QString budgetName;       // what a budget field is for: "Weekly limit"
    QString hint;             // one sentence of guidance for an agent reading the status
    std::int64_t length = 0;  // ms
    Reset reset = Reset::Scheduled;
    Show show = Show::Always;
    // Only responses of a model family starting with this count towards the
    // window (a provider's per-model allowance); empty: every response.
    QString modelFilter;
    // The provider's main window: it names the account a reset belongs to,
    // orders the projects, and is the one the by-model breakdown is of.
    bool primary = false;

    [[nodiscard]] QString name() const { return title.isEmpty() ? label : title; }
    [[nodiscard]] bool counts(const QString &family) const {
        return modelFilter.isEmpty() || family.startsWith(modelFilter);
    }
};

// What a response of each model family costs against the others, in the
// provider's own API prices: the calibration's starting point before it has
// seen enough readings to fit its own, and how a family it hasn't seen is
// scaled from the ones it has.
struct Prices {
    QHash<QString, double> byFamily;
    double fallback = 1;  // for a family not listed
    [[nodiscard]] double of(const QString &family) const { return byFamily.value(family, fallback); }
};

// What a provider is, as far as the rest of allot needs to know.
struct ProviderInfo {
    QString id;        // "codex": stored with every row
    QString name;      // "Codex CLI": what to call the agent
    QString planName;  // "Codex plan": what its limits are the limits of
    QVector<WindowSpec> windows;
    Prices prices;

    [[nodiscard]] const WindowSpec *window(const QString &windowId) const {
        for (const WindowSpec &w : windows)
            if (w.id == windowId)
                return &w;
        return nullptr;
    }
    // The primary window (the first when none says it is).
    [[nodiscard]] const WindowSpec &primary() const {
        for (const WindowSpec &w : windows)
            if (w.primary)
                return w;
        return windows.first();
    }
};
