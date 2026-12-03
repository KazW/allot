#include "infra/agy/setup.h"

#include "infra/agy/projects.h"
#include "qtstd.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

SetupStatus AgySetup::status() const {
    SetupStatus status;
    status.parts = {{"hook", "Budget hook", "not available yet", false, false, {}},
                    {"server", "MCP server", "not available yet", false, false, {}}};
    return status;
}

SetupResult AgySetup::connect(const SetupRequest & /*request*/) { return {"setting up agy is not available yet", {}}; }

SetupResult AgySetup::disconnect() { return {"setting up agy is not available yet", {}}; }

SessionEvent AgySetup::sessionEvent(const std::string &payload) const {
    const QJsonObject o = QJsonDocument::fromJson(QByteArray::fromStdString(payload)).object();
    SessionEvent event;
    const QString root = o.value("rootConversationId").toString();
    event.session = toStd(root.isEmpty() ? o.value("conversationId").toString() : root);
    event.transcript = toStd(o.value("transcriptPath").toString());
    const QString cwd = AgyProjects::pathOf(o.value("cwd").toString());
    if (!cwd.isEmpty())
        event.directories.push_back(toStd(cwd));
    const QJsonArray workspaces = o.value("workspacePaths").toArray();
    for (const auto &workspace : workspaces) {
        const QString path = AgyProjects::pathOf(workspace.toString());
        if (!path.isEmpty())
            event.directories.push_back(toStd(path));
    }
    return event;
}
