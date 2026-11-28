#pragma once

#include <QString>

namespace ClaudeModels {
// The model family a response is priced as: opus, sonnet, haiku, fable, or
// other, with "-fast" appended for fast mode, which costs more per token.
QString family(const QString &model, const QString &speed = {});
}
