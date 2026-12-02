#pragma once

// AlarmListModel —— 报警中心列表
//
// 数据来源两条路径：
//   1. 启动时从 app.alarm_event 加载"未关闭"的报警（state IN (Pending, Active, Acked)）
//   2. 运行时由 AlarmEngine 的信号增量插入/更新
//
// 为什么不用 QSqlTableModel：
//   * 报警需要"状态机"语义，不是简单的 CRUD
//   * 需要在 GUI 线程里做增量更新（dataChanged），而不是整体刷新
//   * 需要按严重度/状态做本地过滤（W5 的 QSortFilterProxyModel 子类）

#include "core/domain.h"

#include <QAbstractListModel>
#include <QDateTime>
#include <QHash>

#include <QtQml>

namespace ip {
class AlarmEngine;
class PgPool;
}

class AlarmListModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int activeCount READ activeCount NOTIFY countChanged)
    Q_PROPERTY(int ackedCount READ ackedCount NOTIFY countChanged)

public:
    enum Roles {
        EventIdRole = Qt::UserRole + 1,
        RuleNameRole,
        TagCodeRole,
        SeverityRole,
        SeverityTextRole,
        StateRole,
        StateTextRole,
        ValueRole,
        RaisedAtRole,
        RaisedAgoRole,
        AckedByRole,
        CanAckRole,
    };
    Q_ENUM(Roles)

    explicit AlarmListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return m_rows.size(); }
    int activeCount() const;
    int ackedCount() const;

    void setPool(ip::PgPool *pool) { m_pool = pool; }
    void bindTo(ip::AlarmEngine *engine);

    // 从数据库加载当前未关闭的报警
    Q_INVOKABLE bool reload();

    // QML：确认某条报警
    Q_INVOKABLE bool acknowledge(int row);

signals:
    void countChanged();

private slots:
    void onAlarmRaised(qint64 eventId, int severity, const QString &ruleName,
                       double value, const QString &tagCode);
    void onAlarmUpdated(qint64 eventId, int newState);

private:
    struct Row {
        qint64 eventId = 0;
        QString ruleName;
        QString tagCode;
        int severity = 1;
        int state = 0;
        double value = 0.0;
        QDateTime raisedAt;
        QString ackedBy;
    };

    int indexOfEvent(qint64 eventId) const;

    QVector<Row> m_rows;
    ip::AlarmEngine *m_engine = nullptr;
    ip::PgPool *m_pool = nullptr;
};
