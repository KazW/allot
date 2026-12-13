#include "infra/workspace/gitworkspace.h"

#include "qtstd.h"

#include <QFileInfo>
#include <QProcess>

#include <algorithm>

bool GitWorkspace::holdsCheckouts(const std::string &directory) const {
    const QString dir = toQt(directory);
    return QFileInfo::exists(dir + "/.repo") || QFileInfo::exists(dir + "/.bare");
}

QString GitWorkspace::nameInUrl(const QString &url) {
    QString text = url.trimmed();
    while (text.endsWith('/'))
        text.chop(1);
    if (text.endsWith(".git"))
        text.chop(4);
    const qsizetype cut = std::max(text.lastIndexOf('/'), text.lastIndexOf(':'));
    return text.mid(cut + 1);
}

std::string GitWorkspace::repositoryName(const std::string &directory) const {
    const QString dir = toQt(directory);
    if (!QFileInfo(dir).isDir())
        return {};
    QProcess git;
    git.setProcessChannelMode(QProcess::SeparateChannels);
    git.start("git", {"-C", dir, "config", "--get", "remote.origin.url"});
    if (!git.waitForFinished(2000)) {
        git.kill();
        git.waitForFinished(500);
        return {};
    }
    if (git.exitStatus() != QProcess::NormalExit || git.exitCode() != 0)
        return {};
    return toStd(nameInUrl(QString::fromUtf8(git.readAllStandardOutput())));
}
