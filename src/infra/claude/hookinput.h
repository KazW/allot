#pragma once

#include "domain/session.h"

#include <QJsonObject>

namespace ClaudeHook {
// What Claude Code pipes to a hook or the status line: the session, its
// transcript, the directories it works in (the project's own first, since
// that's where the transcript's folder is named from), and the plan's
// rate limits.
SessionEvent parse(const QJsonObject &input);
}
