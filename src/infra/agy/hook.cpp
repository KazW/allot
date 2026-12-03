#include "infra/agy/hook.h"

#include "qtstd.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>

namespace {
constexpr int MaxNotes = 256;  // files looked at per prune
constexpr int NoteLifeDays = 7;
constexpr qint64 MaxNoteBytes = 4096;  // what a note this program wrote takes

QString digest(const QString &text) {
    return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex());
}

// invocationNum as a number, whether the payload wrote it as one or as text.
std::int64_t invocationOf(const QJsonValue &value) {
    if (value.isDouble())
        return static_cast<std::int64_t>(value.toInteger(-1));
    if (value.isString()) {
        bool ok = false;
        const qlonglong n = value.toString().toLongLong(&ok);
        return ok ? static_cast<std::int64_t>(n) : -1;
    }
    return -1;
}

std::string json(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString();
}

// A step agy shows the user and ends the run with (terminationBehavior).
std::string terminate(const std::string &sentence) {
    const QJsonObject error{{"userMessage", "allot: " + toQt(sentence)}};
    return json(
        {{"injectSteps", QJsonArray{QJsonObject{{"errorMessage", error}}}}, {"terminationBehavior", "terminate"}});
}

// A step the model reads and carries on from.
std::string tell(const QString &message) {
    const QJsonObject system{{"systemMessage", message}};
    return json({{"injectSteps", QJsonArray{QJsonObject{{"systemMessage", system}}}}});
}
}

namespace AgyHook {
Call parse(const QJsonObject &payload) {
    Call call;
    const QString conversation = payload.value("conversationId").toString();
    const QString root = payload.value("rootConversationId").toString();
    call.conversation = toStd(conversation);
    call.subagent = !root.isEmpty() && !conversation.isEmpty() && root != conversation;
    call.input = toStd(digest(payload.value("lastUserInput").toString()));
    call.invocation = invocationOf(payload.value("invocationNum"));
    return call;
}

Phase phaseOf(const Call &call, const std::optional<Mark> &previous) {
    if (call.subagent)
        return Phase::Later;
    if (!previous) {
        if (call.invocation >= 0)
            return call.invocation <= 1 ? Phase::First : Phase::Later;
        return call.conversation.empty() ? Phase::Later : Phase::First;
    }
    if (previous->input != call.input)
        return Phase::First;
    return call.invocation >= 0 && call.invocation <= previous->invocation ? Phase::First : Phase::Later;
}

Answer answer(Phase phase, bool warnedBefore, const HookVerdict &verdict) {
    Answer reply;
    if (phase == Phase::First) {
        if (!verdict.blocked.empty())
            reply.json = terminate(verdict.blocked);
        else if (!verdict.nearing.empty())
            reply.json = tell(QStringLiteral("allot: %1. Prefer the cheaper approach and tell the user before "
                                             "large work.")
                                  .arg(toQt(verdict.nearing)));
        reply.warned = !reply.json.empty();
        return reply;
    }
    // A turn already running is never stopped: it hears of it once.
    reply.warned = warnedBefore;
    const std::string &sentence = verdict.blocked.empty() ? verdict.nearing : verdict.blocked;
    if (!warnedBefore && !sentence.empty()) {
        reply.json = tell(QStringLiteral("allot: %1. This turn is already running, so it goes on; finish up "
                                         "and tell the user.")
                              .arg(toQt(sentence)));
        reply.warned = true;
    }
    return reply;
}

Mark markOf(const Call &call, bool warned) { return {call.input, call.invocation, warned}; }

QString Marks::fileOf(const std::string &conversation) const {
    return m_directory + "/" + digest(toQt(conversation)).left(32) + ".json";
}

std::optional<Mark> Marks::find(const std::string &conversation) const {
    QFile file(fileOf(conversation));
    if (!file.open(QIODevice::ReadOnly) || file.size() > MaxNoteBytes)
        return std::nullopt;
    const QJsonObject o = QJsonDocument::fromJson(file.readAll()).object();
    if (!o.contains("input"))
        return std::nullopt;
    return Mark{toStd(o.value("input").toString()), static_cast<std::int64_t>(o.value("invocation").toInteger(-1)),
                o.value("warned").toBool()};
}

void Marks::prune() const {
    const QFileInfoList files =
        QDir(m_directory).entryInfoList({"*.json"}, QDir::Files | QDir::NoSymLinks, QDir::Time | QDir::Reversed);
    const QDateTime cutoff = QDateTime::currentDateTimeUtc().addDays(-NoteLifeDays);
    int looked = 0;
    for (const QFileInfo &info : files) {
        // Oldest first: the first one still fresh ends it.
        if (++looked > MaxNotes || info.lastModified() >= cutoff)
            break;
        static_cast<void>(QFile::remove(info.absoluteFilePath()));
    }
}

bool Marks::save(const std::string &conversation, const Mark &mark) const {
    QDir().mkpath(m_directory);
    QSaveFile file(fileOf(conversation));
    const QJsonObject o{
        {"input", toQt(mark.input)}, {"invocation", static_cast<qint64>(mark.invocation)}, {"warned", mark.warned}};
    if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(o).toJson(QJsonDocument::Compact)) < 0
        || !file.commit())
        return false;
    prune();
    return true;
}
}
