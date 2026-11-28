#include "infra/claude/hookinput.h"

#include "infra/claude/readings.h"

namespace ClaudeHook {
SessionEvent parse(const QJsonObject &input) {
    SessionEvent event;
    event.session = input.value("session_id").toString();
    event.transcript = input.value("transcript_path").toString();
    const QJsonObject workspace = input.value("workspace").toObject();
    for (const QString &dir : {workspace.value("project_dir").toString(), input.value("cwd").toString(),
                               workspace.value("current_dir").toString()})
        if (!dir.isEmpty())
            event.directories.append(dir);
    event.readings = Readings::fromStatusLine(input, 0);
    return event;
}
}
