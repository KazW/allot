#pragma once

#include "domain/report.h"
#include "domain/window.h"

#include <string>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

// allot's MCP server on stdio (newline-delimited JSON-RPC). Tools report the
// budgets; the budget skill is served over MCP (the io.modelcontextprotocol/skills
// extension), so registering the server once at user scope gives every
// session of the provider both, with nothing installed per project.
class McpServer {
  public:
    // providerId names the provider whose budgets the tools report; empty is the default one.
    explicit McpServer(QString directory, QString providerId = {});

    int run();  // until stdin closes
    // One request (or notification) in, one response out; an empty object
    // means no response. Public so the tests can drive it without pipes.
    QJsonObject handle(const QJsonObject &request);

    static QJsonObject capabilities();

  private:
    QJsonObject dispatch(const QJsonObject &request);
    [[nodiscard]] static QJsonObject result(const QJsonValue &id, const QJsonObject &payload);
    [[nodiscard]] static QJsonObject error(const QJsonValue &id, int code, const QString &message);
    QJsonObject callTool(const QString &name, const QJsonObject &arguments, bool *isError);
    [[nodiscard]] QJsonObject skillEntry() const;
    [[nodiscard]] QJsonObject budgetStatus(const Report &report, const QString &directory,
                                           const std::string &key) const;
    [[nodiscard]] QJsonArray toolList() const;

    QString m_providerId;  // the provider whose budgets the tools report
    ProviderInfo m_info;   // what the texts say about the agent and its limits
    QString m_directory;
    QByteArray m_skill;
    QString m_instructions;
};
