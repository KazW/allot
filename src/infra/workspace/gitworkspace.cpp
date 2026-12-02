#include "infra/workspace/gitworkspace.h"

#include "qtstd.h"

#include <QFileInfo>

bool GitWorkspace::holdsCheckouts(const std::string &directory) const {
    const QString dir = toQt(directory);
    return QFileInfo::exists(dir + "/.repo") || QFileInfo::exists(dir + "/.bare");
}
