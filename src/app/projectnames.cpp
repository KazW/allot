#include "app/projectnames.h"
#include "qtstd.h"

// A worktree workspace (a bare repo in <name>/.repo, as mkws makes, or
// <name>/.bare) puts every checkout in a folder named after its branch, so
// "master" alone says nothing: name it "<name>/master".
QString ProjectNames::displayName(const QString &path) const {
    const qsizetype slash = path.lastIndexOf('/');
    QString leaf = path.mid(slash + 1);
    const QString parent = slash > 0 ? path.left(slash) : (slash == 0 ? QStringLiteral("/") : QString());
    if (!parent.isEmpty() && m_workspaces.holdsCheckouts(toStd(parent)))
        return parent.mid(parent.lastIndexOf('/') + 1) + "/" + leaf;
    return leaf;
}
