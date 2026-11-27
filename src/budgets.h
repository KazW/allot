#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>

// A project's share of the plan, in percent of each limit window. A negative
// value means no budget for that window.
struct Budget {
    double weekly = -1;
    double session = -1;
    double fable = -1;  // share of Fable's own weekly allowance
    bool isSet() const { return weekly >= 0 || session >= 0 || fable >= 0; }
    bool operator==(const Budget &o) const { return weekly == o.weekly && session == o.session && fable == o.fable; }
};

// The budgets file (~/.config/allot/budgets.json), keyed by project path:
// {"projects": {"/home/me/Work/app": {"weekly": 25, "session": 40, "fable": 30}}}
class Budgets {
public:
    explicit Budgets(const QString &path = {});

    bool load(QString *error = nullptr);
    // Written beside the target and renamed over it, so a crash never leaves
    // half a file.
    bool save(QString *error = nullptr) const;

    QHash<QString, Budget> all() const { return m_budgets; }
    Budget get(const QString &project) const { return m_budgets.value(project); }
    void set(const QString &project, const Budget &budget);
    void clear(const QString &project);
    QJsonObject toJson() const;
    void fromJson(const QJsonObject &o);

private:
    QString m_path;
    QHash<QString, Budget> m_budgets;
};
