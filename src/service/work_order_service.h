#pragma once

// WorkOrderService —— 工单：报警转工单 + 抢单
//
// 面试重点：SELECT ... FOR UPDATE SKIP LOCKED
//
// 问题：多个运维同时打开"待领取"列表，都要点"领取"。
//   朴素做法 SELECT ... FOR UPDATE 会让第二个人的事务阻塞等待，
//   界面转圈，体验极差；用 WHERE assignee IS NULL 又会有竞态
//   （两个人都看到 NULL，都 UPDATE 成功，最后一个覆盖第一个）。
//
// SKIP LOCKED 的语义：
//   "跳过已经被别人锁住的行，直接给我一行可用的"。
//   多个人同时抢单时，各自拿到不同的行，互不阻塞。
//   这是 PostgreSQL 9.5+ 做任务队列的标准做法。
//
// 配合乐观锁：
//   领取成功后用 version 列记录，后续状态变更要求版本匹配，
//   防止"我领了单，别人又把它改了"。

#include "core/domain.h"
#include "core/result.h"

#include <QDateTime>
#include <QObject>
#include <QVariantList>
#include <QVector>

// 注意：这里不 include <QtQml>。
// WorkOrderService 由 AppServices 以 QObject* 暴露给 QML，
// 不需要 QML_ELEMENT 注册 —— 那样会让 ip_service 依赖 Qt Qml，
// 而 service 层应该只依赖 Core。
namespace ip {

class PgPool;

// 工单状态机：draft → released → in_progress → done → closed
enum class WorkOrderState : quint8 {
    Draft = 0,
    Released = 1,
    InProgress = 2,
    Done = 3,
    Closed = 4,
};

inline const char *workOrderStateName(WorkOrderState s) noexcept
{
    switch (s) {
    case WorkOrderState::Draft:      return "draft";
    case WorkOrderState::Released:   return "released";
    case WorkOrderState::InProgress: return "in_progress";
    case WorkOrderState::Done:       return "done";
    case WorkOrderState::Closed:     return "closed";
    }
    return "unknown";
}

struct WorkOrder {
    qint64 id = 0;
    QString code;
    qint64 alarmId = 0;
    QString title;
    QString assignee;
    WorkOrderState state = WorkOrderState::Draft;
    int version = 0;
    QDateTime createdAt;
    QDateTime updatedAt;
};

} // namespace ip

// WorkOrderService 保持在全局命名空间：
// 它被 AppServices 以 QObject* 暴露给 QML，注册路径简单。
// 内部实现引用 ip::WorkOrderState 等类型。
class WorkOrderService : public QObject
{
    Q_OBJECT

    Q_PROPERTY(int openCount READ openCount NOTIFY countsChanged)
    Q_PROPERTY(int myCount READ myCount NOTIFY countsChanged)
    Q_PROPERTY(QString currentUser READ currentUser WRITE setCurrentUser
               NOTIFY currentUserChanged)

public:
    explicit WorkOrderService(QObject *parent = nullptr);

    void setPool(ip::PgPool *pool) { m_pool = pool; }

    QString currentUser() const { return m_currentUser; }
    void setCurrentUser(const QString &user);

    int openCount() const;
    int myCount() const;

    // 报警转工单（同事务内写工单 + 审计）
    Q_INVOKABLE bool createFromAlarm(qint64 alarmId, const QString &title);

    // 抢单：SKIP LOCKED。成功返回工单 id，失败返回 -1。
    Q_INVOKABLE qint64 claimNext();

    // 状态流转（乐观锁）
    Q_INVOKABLE bool transition(qint64 workOrderId, int newState);

    // 查询
    Q_INVOKABLE QVariantList listOpen(int limit = 50);
    Q_INVOKABLE QVariantList listMine(int limit = 50);

    // QML 也要能调（刷新按钮、NOTIFY 回调后重算计数）。
    // 漏了 Q_INVOKABLE 的后果不是"静默失败"，而是在 QML 里抛 TypeError，
    // 把同一个函数里后面的语句全部中断 —— 这个坑真的踩过一次。
    Q_INVOKABLE void reloadCounts();

signals:
    void countsChanged();
    void currentUserChanged();
    void claimed(qint64 workOrderId, const QString &code);
    void claimFailed(const QString &reason);
    void transitionFailed(const QString &reason);

private:
    bool legalTransition(ip::WorkOrderState from, ip::WorkOrderState to) const;

    ip::PgPool *m_pool = nullptr;
    QString m_currentUser = QStringLiteral("operator");
    int m_openCount = 0;
    int m_myCount = 0;
};
