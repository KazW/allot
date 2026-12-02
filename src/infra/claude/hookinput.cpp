#include "infra/claude/hookinput.h"

#include "infra/claude/readings.h"
#include "qtstd.h"

namespace ClaudeHook {
SessionEvent parse(const QJsonObject &input) {
    SessionEvent event;
    event.session = toStd(input.value("session_id").toString());
    event.transcript = toStd(input.value("transcript_path").toString());
    const QJsonObject workspace = input.value("workspace").toObject();
    for (const QString &dir : {workspace.value("project_dir").toString(), input.value("cwd").toString(),
                               workspace.value("current_dir").toString()})
        if (!dir.isEmpty())
            event.directories.push_back(toStd(dir));
    const auto readings = Readings::fromStatusLine(input, 0);
    event.readings.assign(readings.begin(), readings.end());
    return event;
}
}
