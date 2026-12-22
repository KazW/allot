#include "infra/http/tokencaps.h"

#include "infra/http/hubpolicy.h"
#include "qtstd.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QStringList>
#include <algorithm>
#include <cstdint>

namespace {
// The first of the object's fields that isn't one of `known`; empty when all are.
QString unknownField(const QJsonObject &json, const QStringList &known) {
    const QStringList keys = json.keys();
    const auto found =
        std::find_if(keys.begin(), keys.end(), [&known](const QString &key) { return !known.contains(key); });
    return found == keys.end() ? QString() : *found;
}

// A window's cap, 0 when it is left out; false when it isn't a positive whole number.
bool readTokens(const QJsonValue &value, std::int64_t *tokens) {
    *tokens = value.isUndefined() ? 0 : value.toInteger(0);
    return value.isUndefined() || *tokens > 0;
}

// One account's caps, added to `caps`; false, with the reason, when it isn't that.
bool readCap(const QJsonValue &value, std::map<std::string, TokenCap> *caps, QString *error) {
    const QJsonObject json = value.toObject();
    const QString account = json["account"].toString();
    const QJsonObject windows = json["windows"].toObject();
    if (account.trimmed().isEmpty() || windows.isEmpty()) {
        *error = QStringLiteral(R"(it needs an "account" and its "windows", such as {"5h": 2000000})");
        return false;
    }
    if (const QString field = unknownField(json, {"account", "windows"}); !field.isEmpty()) {
        *error = QStringLiteral("no field \"%1\" in an account's caps").arg(field);
        return false;
    }
    if (const QString window = unknownField(windows, {"5h", "7d"}); !window.isEmpty()) {
        *error = QStringLiteral("no window \"%1\"; there are 5h and 7d").arg(window);
        return false;
    }
    TokenCap cap;
    if (!readTokens(windows["5h"], &cap.inShort) || !readTokens(windows["7d"], &cap.inLong)) {
        *error = QStringLiteral("a cap is a whole number of tokens, more than 0");
        return false;
    }
    if (!caps->emplace(toStd(account), cap).second) {
        *error = QStringLiteral("a second entry for account \"%1\"").arg(account);
        return false;
    }
    return true;
}
}  // namespace

std::optional<std::map<std::string, TokenCap>> parseTokenCaps(const QByteArray &text, const QString &provider,
                                                              QString *error) {
    if (text.size() > MaxPolicyBytes) {
        *error = QStringLiteral("it is larger than %1 bytes").arg(MaxPolicyBytes);
        return std::nullopt;
    }
    QJsonParseError problem;
    const QJsonDocument doc = QJsonDocument::fromJson(plainJson(text), &problem);
    if (problem.error != QJsonParseError::NoError) {
        const auto line = text.left(problem.offset).count('\n') + 1;
        *error = QStringLiteral("line %1: %2").arg(line).arg(problem.errorString());
        return std::nullopt;
    }
    const QJsonObject top = doc.object();
    const QString other = unknownField(top, {provider});
    if (!other.isEmpty() || !top[provider].isArray()) {
        *error = other.isEmpty() ? QStringLiteral("it has no \"%1\" list of accounts").arg(provider)
                                 : QStringLiteral("no caps for \"%1\", only for %2").arg(other, provider);
        return std::nullopt;
    }
    const QJsonArray list = top[provider].toArray();
    if (list.size() > MaxPolicyEntries) {
        *error = QStringLiteral("it has more than %1 accounts").arg(MaxPolicyEntries);
        return std::nullopt;
    }
    std::map<std::string, TokenCap> caps;
    for (qsizetype i = 0; i < list.size(); ++i) {
        QString why;
        if (!readCap(list.at(i), &caps, &why)) {
            *error = QStringLiteral("%1[%2]: %3").arg(provider).arg(i).arg(why);
            return std::nullopt;
        }
    }
    return caps;
}
