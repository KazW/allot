#pragma once

#include "domain/integration.h"
#include "qtstd.h"

#include <QCoreApplication>
#include <QLocale>
#include <QString>
#include <QStringList>

// What the window and the CLI say about an agent's setup, written from the
// parts the provider's own setup reports, so no message names a part (or an
// agent) the provider does not have.
namespace setuptext {

// A part's label in the language, lowercased at its first letter unless it
// starts an acronym ("MCP server"), for use inside a sentence.
inline QString partName(const SetupPart &part) {
    const QByteArray source = QByteArray::fromStdString(part.label);
    QString name = QCoreApplication::translate("SetupPart", source.constData());
    if (name.size() > 1 && name.at(0).isUpper() && name.at(1).isLower())
        name[0] = name.at(0).toLower();
    return name;
}

// The parts that are (or, with done false, are not yet) set up, as a list in the language's own style.
inline QString partList(const SetupStatus &status, bool done) {
    QStringList names;
    for (const SetupPart &part : status.parts)
        if (part.done == done)
            names << partName(part);
    return QLocale().createSeparatedList(names);
}

// Every part the provider's setup has, set up or not.
inline QString allParts(const SetupStatus &status) {
    QStringList names;
    names.reserve(static_cast<qsizetype>(status.parts.size()));
    for (const SetupPart &part : status.parts)
        names << partName(part);
    return QLocale().createSeparatedList(names);
}

}  // namespace setuptext
