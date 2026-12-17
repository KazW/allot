#include "infra/http/hubpolicy.h"

#include "qtstd.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <algorithm>
#include <array>
#include <iterator>
#include <string_view>

namespace {
// Where the string that starts at `from` ends: past its closing quote.
qsizetype pastString(const QByteArray &text, qsizetype from) {
    qsizetype at = from + 1;
    while (at < text.size() && text.at(at) != '"')
        at += text.at(at) == '\\' ? 2 : 1;
    return std::min(at + 1, text.size());
}

// Where the comment that starts at `from` ends; `from` when none starts there.
qsizetype pastComment(const QByteArray &text, qsizetype from) {
    const QByteArray opening = text.mid(from, 2);
    if (opening == "//") {
        const qsizetype end = text.indexOf('\n', from);
        return end < 0 ? text.size() : end;
    }
    // One that never closes is left in, for the JSON reader to refuse:
    // whatever follows it would be read as a comment.
    if (opening == "/*") {
        const qsizetype end = text.indexOf("*/", from + 2);
        return end < 0 ? from : end + 2;
    }
    return from;
}

// Whether a comma after this character, the last one that wasn't space or a
// comment, follows a member or an element: one after an opening bracket, a
// colon or another comma is a mistake, and is left for the JSON reader.
bool endsValue(char last) { return last != '\0' && std::string_view("[{,:").find(last) == std::string_view::npos; }

// A list of names that aren't empty; false when it is anything else.
bool readNames(const QJsonValue &value, std::vector<std::string> *names) {
    if (!value.isArray())
        return false;
    const QJsonArray list = value.toArray();
    if (list.size() > MaxPolicyEntries)
        return false;
    const bool named =
        std::all_of(list.begin(), list.end(), [](const auto &name) { return !name.toString().trimmed().isEmpty(); });
    if (!named)
        return false;
    std::transform(list.begin(), list.end(), std::back_inserter(*names),
                   [](const auto &name) { return toStd(name.toString()); });
    return true;
}

bool readGroups(const QJsonValue &value, HubPolicy *policy, QString *error) {
    if (!value.isUndefined() && !value.isObject()) {
        *error = QStringLiteral("\"groups\" must be an object");
        return false;
    }
    const QJsonObject groups = value.toObject();
    if (groups.size() > MaxPolicyEntries) {
        *error = QStringLiteral("\"groups\" has more than %1 groups").arg(MaxPolicyEntries);
        return false;
    }
    for (auto it = groups.begin(); it != groups.end(); ++it) {
        std::vector<std::string> members;
        if (!readNames(it.value(), &members)) {
            *error = QStringLiteral("groups.%1 must be a list of at most %2 names").arg(it.key()).arg(MaxPolicyEntries);
            return false;
        }
        policy->groups.insert_or_assign(toStd(it.key()), std::move(members));
    }
    return true;
}

// The capabilities a rule may name, besides "*" for all of them.
struct Capability {
    const char *name;
    HubAction action;
};
constexpr std::array Capabilities{
    Capability{"usage:push", HubAction::Push},
    Capability{"usage:read", HubAction::Read},
    Capability{"readings:push", HubAction::PushReadings},
};

bool readActions(const std::vector<std::string> &capabilities, HubPolicy::Rule *rule, QString *error) {
    for (const std::string &capability : capabilities) {
        if (capability == "*") {
            std::transform(Capabilities.begin(), Capabilities.end(), std::back_inserter(rule->actions),
                           [](Capability each) { return each.action; });
            continue;
        }
        const auto *const found = std::find_if(Capabilities.begin(), Capabilities.end(),
                                               [&capability](Capability each) { return capability == each.name; });
        if (found == Capabilities.end()) {
            *error = QStringLiteral("no capability \"%1\"; there are usage:push, usage:read, readings:push and *")
                         .arg(toQt(capability));
            return false;
        }
        rule->actions.push_back(found->action);
    }
    return true;
}

bool readRule(const QJsonObject &json, HubPolicy *policy, QString *error) {
    const QStringList keys = json.keys();
    const auto unknown = std::find_if(keys.begin(), keys.end(),
                                      [](const QString &key) { return key != "principals" && key != "capabilities"; });
    if (unknown != keys.end()) {
        *error = QStringLiteral("no field \"%1\" in a rule").arg(*unknown);
        return false;
    }
    HubPolicy::Rule rule;
    std::vector<std::string> capabilities;
    if (!readNames(json["principals"], &rule.principals) || !readNames(json["capabilities"], &capabilities)) {
        *error = QStringLiteral("a rule needs a list of principals and a list of capabilities, of at most %1 each")
                     .arg(MaxPolicyEntries);
        return false;
    }
    for (const std::string &principal : rule.principals)
        if (const QString name = toQt(principal);
            name.startsWith("group:") && policy->groups.count(toStd(name.mid(6))) == 0) {
            *error = QStringLiteral("no group \"%1\"").arg(name.mid(6));
            return false;
        }
    if (!readActions(capabilities, &rule, error))
        return false;
    policy->rules.push_back(std::move(rule));
    return true;
}
}  // namespace

QByteArray plainJson(const QByteArray &hujson) {
    QByteArray json = hujson;
    const auto blank = [&json](qsizetype from, qsizetype to) {
        for (qsizetype i = from; i < to; ++i)
            if (json.at(i) != '\n')
                json[i] = ' ';
    };
    qsizetype comma = -1;  // the last comma after a value, while nothing has followed it
    char last = '\0';      // the last character that isn't space or a comment
    // loop bound: each pass moves on by at least one character
    for (qsizetype at = 0; at < hujson.size();) {
        const char c = hujson.at(at);
        if (const qsizetype end = pastComment(hujson, at); end > at) {
            blank(at, end);
            at = end;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            ++at;
            continue;
        }
        if ((c == '}' || c == ']') && comma >= 0)
            blank(comma, comma + 1);
        comma = c == ',' && endsValue(last) ? at : -1;
        last = c;
        at = c == '"' ? pastString(hujson, at) : at + 1;
    }
    return json;
}

std::optional<HubPolicy> parseHubPolicy(const QByteArray &text, QString *error) {
    if (text.size() > MaxPolicyBytes) {
        *error = QStringLiteral("it is larger than %1 bytes").arg(MaxPolicyBytes);
        return std::nullopt;
    }
    QJsonParseError problem;
    const QJsonDocument doc = QJsonDocument::fromJson(plainJson(text), &problem);
    if (problem.error != QJsonParseError::NoError || !doc.isObject()) {
        const auto line = text.left(problem.offset).count('\n') + 1;
        *error = doc.isNull() ? QStringLiteral("line %1: %2").arg(line).arg(problem.errorString())
                              : QStringLiteral("it isn't a JSON object");
        return std::nullopt;
    }
    const QJsonObject top = doc.object();
    HubPolicy policy;
    if (!readGroups(top["groups"], &policy, error))
        return std::nullopt;
    if (!top["allot"].isArray()) {
        *error = QStringLiteral("it has no \"allot\" list of rules");
        return std::nullopt;
    }
    const QJsonArray rules = top["allot"].toArray();
    if (rules.size() > MaxPolicyEntries) {
        *error = QStringLiteral("\"allot\" has more than %1 rules").arg(MaxPolicyEntries);
        return std::nullopt;
    }
    for (qsizetype i = 0; i < rules.size(); ++i) {
        QString why = QStringLiteral("a rule must be an object");
        if (!rules.at(i).isObject() || !readRule(rules.at(i).toObject(), &policy, &why)) {
            *error = QStringLiteral("allot[%1]: %2").arg(i).arg(why);
            return std::nullopt;
        }
    }
    return policy;
}
