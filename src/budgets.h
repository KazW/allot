#pragma once

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>

// A project's share of the plan, in percent of each limit window. A negative
// value means no budget for that window.
struct Budget {
    double weekly = -1;
    double session = -1;
    double fable = -1;  // share of Fable's own weekly allowance
    [[nodiscard]] bool isSet() const { return weekly >= 0 || session >= 0 || fable >= 0; }
    bool operator==(const Budget &o) const { return weekly == o.weekly && session == o.session && fable == o.fable; }
};

// The budgets file (~/.config/allot/budgets.json), keyed by project path:
// {"projects": {"/home/me/Work/app": {"weekly": 25, "session": 40, "fable": 30}},
//  "names":    {"/home/me/Work/app": "storefront"},
//  "merges":   {"/home/me/Work/old-app": "/home/me/Work/app"},
//  "mergeOrder": ["/home/me/Work/old-app"]}  // oldest merge first
// Display names and merges live in the same file because they are the same
// kind of per-project setting, and so the window's undo history (which
// snapshots toJson) covers all three. A merge is only a mapping: nothing is
// removed from "projects", so unmerging restores the earlier split exactly.
class Budgets {
  public:
    explicit Budgets(const QString &path = {});

    bool load(QString *error = nullptr);
    // Written beside the target and renamed over it, so a crash never leaves
    // half a file.
    bool save(QString *error = nullptr) const;

    [[nodiscard]] QHash<QString, Budget> all() const { return m_budgets; }
    [[nodiscard]] Budget get(const QString &project) const { return m_budgets.value(project); }
    void set(const QString &project, const Budget &budget);
    void clear(const QString &project);

    // The budget that governs a project: its own, or when it has none, that
    // of the project that joined it first and has one (see mergedInto), so a
    // later merge never changes which budget governs. A merged project's own
    // entry is kept but ignored while the merge lasts.
    [[nodiscard]] Budget effective(const QString &project) const;
    // The project whose budget entry effective() uses; empty when none has one.
    [[nodiscard]] QString governing(const QString &project) const;

    // The display name set for a project, or empty for its folder name.
    [[nodiscard]] QString name(const QString &project) const { return m_names.value(project); }
    void setName(const QString &project, const QString &name);
    [[nodiscard]] QHash<QString, QString> names() const { return m_names; }

    // Merges: FROM's usage, history and budget count under INTO.
    [[nodiscard]] QHash<QString, QString> merges() const { return m_merges; }
    // The project a path ends up in after following every merge.
    [[nodiscard]] QString resolve(const QString &project) const;
    // Every project merged into target, directly or through a chain, in the
    // order they joined it (a chain joins when its last link was made).
    [[nodiscard]] QStringList mergedInto(const QString &target) const;
    // Refuses merging a project into itself and merges that would loop. An
    // error leaves everything unchanged.
    bool merge(const QString &from, const QString &into, QString *error = nullptr);
    void unmerge(const QString &from) {
        m_merges.remove(from);
        m_order.removeAll(from);
    }

    [[nodiscard]] QJsonObject toJson() const;
    void fromJson(const QJsonObject &o);

  private:
    QString m_path;
    QHash<QString, Budget> m_budgets;
    QHash<QString, QString> m_names, m_merges;
    QStringList m_order;  // merged projects, oldest merge first
};
