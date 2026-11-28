#include "infra/workspace/gitworkspace.h"

#include <QFileInfo>

bool GitWorkspace::holdsCheckouts(const QString &directory) const {
    return QFileInfo::exists(directory + "/.repo") || QFileInfo::exists(directory + "/.bare");
}
