#pragma once

#include <QString>
#include <optional>
#include <string>
#include <string_view>

// The conversions between the core's text (std::string, UTF-8) and Qt's. Only
// adapters, and the services that haven't been moved off Qt yet, include this;
// the core's own files never do.
inline std::string toStd(const QString &text) { return text.toStdString(); }

// Never null: empty text becomes an empty QString that is not null, so a bind of
// it is '' and never NULL. A value that may be absent is a std::optional and
// is bound by its adapter (nullopt is NULL), not through this.
inline QString toQt(std::string_view text) {
    if (text.empty())
        return {QLatin1String("")};
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

inline QString toQt(const std::string &text) { return toQt(std::string_view(text)); }

// An absent value reads as empty text in the services that haven't been moved yet.
inline QString toQt(const std::optional<std::string> &text) { return text ? toQt(*text) : toQt(std::string_view{}); }
