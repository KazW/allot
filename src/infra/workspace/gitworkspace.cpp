#include "infra/workspace/gitworkspace.h"

#include "qtstd.h"

#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStringList>

#include <algorithm>
#include <cstdint>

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

namespace {
enum class GitAnswer : std::uint8_t { Yes, No, Failed };

// Runs git in a folder (with a short timeout, so a hung git never holds up a
// hook): Yes with its output, No when it says no (a non-zero exit), Failed
// when it couldn't be asked.
GitAnswer askGit(const QString &dir, const QStringList &args, QString *output) {
    QProcess git;
    git.setProcessChannelMode(QProcess::SeparateChannels);
    // Under a git hook, GIT_DIR and its kin name the hook's repository, and
    // git would answer for it instead of for the folder.
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    const QStringList names = env.keys();
    for (const QString &name : names)
        if (name.startsWith(QLatin1String("GIT_")))
            env.remove(name);
    git.setProcessEnvironment(env);
    git.start("git", QStringList{"-C", dir} + args);
    if (!git.waitForFinished(2000)) {
        git.kill();
        git.waitForFinished(500);
        return GitAnswer::Failed;
    }
    if (git.exitStatus() != QProcess::NormalExit)
        return GitAnswer::Failed;
    *output = QString::fromUtf8(git.readAllStandardOutput()).trimmed();
    return git.exitCode() == 0 ? GitAnswer::Yes : GitAnswer::No;
}
}  // namespace

WorkspaceProbe::Repository GitWorkspace::repository(const std::string &directory) const {
    const QString dir = toQt(directory);
    if (!QFileInfo(dir).isDir())
        return {};
    QString top;
    const GitAnswer inside = askGit(dir, {"rev-parse", "--show-toplevel"}, &top);
    if (inside != GitAnswer::Yes)
        return {{}, {}, inside == GitAnswer::Failed};
    Repository repo;
    // The folder's own name for its root, so a caller can tell a checkout's
    // root from a folder inside it.
    repo.root = QFileInfo(dir).canonicalFilePath() == QFileInfo(top).canonicalFilePath() ? directory : toStd(top);
    // Only the repository's own configuration: a global remote.origin.url
    // would name every folder after one repository.
    QString url;
    const GitAnswer origin = askGit(dir, {"config", "--local", "--get", "remote.origin.url"}, &url);
    repo.failed = origin == GitAnswer::Failed;
    if (origin == GitAnswer::Yes)
        repo.name = toStd(nameInUrl(url));
    return repo;
}
