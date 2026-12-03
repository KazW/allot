#include "infra/agy/projects.h"

#include "qtstd.h"

#include <QDir>
#include <QUrl>

QString AgyProjects::pathOf(const QString &uriOrPath) {
    const QString text = uriOrPath.trimmed();
    if (text.startsWith("file:")) {
        const QString local = QUrl(text).toLocalFile();
        return local.isEmpty() ? QString() : QDir::cleanPath(local);
    }
    return text.startsWith('/') ? QDir::cleanPath(text) : QString();
}

std::string AgyProjects::canonical(const std::string &directory) const {
    const QString path = pathOf(toQt(directory));
    return path.isEmpty() ? directory : toStd(path);
}
