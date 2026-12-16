#include "infra/agy/summaries.h"

#include "infra/agy/projects.h"
#include "qtstd.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QSqlQuery>
#include <QUrl>
#include <QUuid>
#include <memory>
#include <string>

namespace {
constexpr int MaxDepth = 16;
}

AgySummaries::AgySummaries(const QString &path)
    : m_name("allot-agy-" + QUuid::createUuid().toString(QUuid::WithoutBraces)) {
    if (!QFileInfo::exists(path))
        return;
    m_db = QSqlDatabase::addDatabase("QSQLITE", m_name);
    m_db.setDatabaseName("file:" + QString::fromLatin1(QUrl::toPercentEncoding(path, "/")) + "?mode=ro");
    m_db.setConnectOptions("QSQLITE_OPEN_URI;QSQLITE_BUSY_TIMEOUT=250");
    m_open = m_db.open();
}

AgySummaries::~AgySummaries() {
    m_db.close();
    m_db = QSqlDatabase();
    if (QSqlDatabase::contains(m_name))
        QSqlDatabase::removeDatabase(m_name);
}

bool AgySummaries::row(const QString &conversation, Row &found) const {
    if (!m_open)
        return false;
    QSqlQuery q(m_db);
    if (!q.prepare("SELECT workspace_uris, parent_conversation_id FROM conversation_summaries "
                   "WHERE conversation_id = ?"))
        return false;
    q.addBindValue(conversation);
    if (!q.exec() || !q.next())
        return false;
    const QJsonArray roots = QJsonDocument::fromJson(q.value(0).toString().toUtf8()).array();
    found.workspace = roots.isEmpty() ? QString() : AgyProjects::pathOf(roots.first().toString());
    found.parent = q.value(1).toString();
    return true;
}

AgyWorkspaces::Opener AgySummaries::opener(const QString &path) {
    return [path] { return std::make_unique<AgySummaries>(path); };
}

AgySummaries::Project AgySummaries::projectOf(const std::string &id) const {
    const QString conversation = toQt(id);
    Row own;
    if (!row(conversation, own))
        return {};
    QSet<QString> seen{conversation};
    Row current = own;
    for (int depth = 0; depth < MaxDepth && !current.parent.isEmpty(); ++depth) {
        if (seen.contains(current.parent))
            return {toStd(own.workspace), false};  // a loop
        seen.insert(current.parent);
        Row parent;
        if (!row(current.parent, parent))
            return {toStd(own.workspace), false};  // the parent has no row (yet)
        current = parent;
    }
    if (!current.parent.isEmpty())
        return {toStd(own.workspace), false};  // too deep
    return {toStd(current.workspace.isEmpty() ? own.workspace : current.workspace), true};
}
