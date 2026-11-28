#pragma once

#include <QFileSystemWatcher>
#include <QHash>
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QVariantMap>

// Follows the Omarchy theme live: the whole palette from colors.toml (not
// just the accent), the Omarchy font, and Hyprland's window rounding, so the
// window looks like the rest of the desktop and changes with it.
class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString accent READ accent NOTIFY changed)
    Q_PROPERTY(QString accentForeground READ accentForeground NOTIFY changed)
    Q_PROPERTY(int radius READ radius NOTIFY changed)
    Q_PROPERTY(bool dark READ dark NOTIFY changed)
    Q_PROPERTY(QString background READ background NOTIFY changed)
    Q_PROPERTY(QString surface READ surface NOTIFY changed)
    Q_PROPERTY(QString sunken READ sunken NOTIFY changed)
    Q_PROPERTY(QString foreground READ foreground NOTIFY changed)
    Q_PROPERTY(QString dim READ dim NOTIFY changed)
    Q_PROPERTY(QString soft READ soft NOTIFY changed)
    Q_PROPERTY(QString selection READ selection NOTIFY changed)
    Q_PROPERTY(QString muted READ muted NOTIFY changed)
    Q_PROPERTY(QString warning READ warning NOTIFY changed)
    Q_PROPERTY(QString danger READ danger NOTIFY changed)
    Q_PROPERTY(QString fontFamily READ fontFamily NOTIFY changed)
    // Every named color in the theme (blue, magenta, ...), for charts.
    Q_PROPERTY(QVariantMap colors READ colors NOTIFY changed)

  public:
    explicit Theme(const QString &currentDirectory = {}, QObject *parent = nullptr, const QString &hyprctl = {},
                   const QString &fontCommand = {});
    ~Theme() override;

    QString accent() const { return color("accent", "#FFD60A"); }
    QString accentForeground() const;
    int radius() const { return m_radius; }
    bool dark() const { return m_dark; }
    QString background() const { return color("background", m_dark ? "#0e0e10" : "#f6f6f4"); }
    QString surface() const { return color("lighter_background", m_dark ? "#18181b" : "#ffffff"); }
    QString sunken() const { return color("dark_background", m_dark ? "#0a0a0c" : "#ececea"); }
    QString foreground() const { return color("foreground", m_dark ? "#e6e6e6" : "#1c1c1c"); }
    QString dim() const { return color("dark_foreground", m_dark ? "#7a7a80" : "#7a7a80"); }
    QString soft() const { return color("light_foreground", m_dark ? "#b8b8bc" : "#444448"); }
    QString selection() const { return color("selection", m_dark ? "#2a2a30" : "#dcdcd8"); }
    QString muted() const { return color("muted", m_dark ? "#34343a" : "#c8c8c4"); }
    QString warning() const { return color("yellow", "#e5c07b"); }
    QString danger() const { return color("red", "#e06c75"); }
    QString fontFamily() const { return m_font; }
    QVariantMap colors() const;

    // Every "#rrggbb" key in a colors.toml, and its mode = "light"/"dark".
    static QHash<QString, QString> readColors(const QString &path, bool *dark = nullptr);

  signals:
    void changed();

  private:
    QString color(const char *key, const char *fallback) const;
    void reload();
    void refreshRounding();
    void refreshFont();

    QString m_directory;
    QHash<QString, QString> m_colors;
    bool m_dark = true;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    QString m_hyprctl;
    int m_radius = 0;
    QProcess m_roundingProcess;
    QTimer m_roundingPoll, m_roundingTimeout;
    QString m_fontCommand;
    QString m_font = "monospace";
    QProcess m_fontProcess;
};
