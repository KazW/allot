#pragma once

#include "domain/report.h"
#include "domain/week_report.h"

#include <QJsonObject>

// The JSON of the reports, for the CLI, the MCP server and the window. The
// core builds none: it hands over plain records.

// Each window's id is a key of its own (so are the ids in a project), and
// "windows" lists them in the provider's order, with what to call them.
QJsonObject reportJson(const Report &report);
// The windows' part of the JSON, for a command that prints more beside it:
// a key per window id, and "windows".
QJsonObject windowsJson(const Report &report);
// "byModel" is the primary window's tokens by model; the same under the key
// "<primary id>ByModel" (weeklyByModel for a provider whose primary window is
// "weekly") for what read it before windows were declared.
QJsonObject projectJson(const Report &report, const ProjectUsage &project);
QJsonObject windowJson(const WindowState &window);
QJsonObject weekReportJson(const WeekReport &week);
