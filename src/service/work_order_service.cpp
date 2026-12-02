#include "service/work_order_service.h"

#include "core/logging.h"
#include "data/pg_connection.h"
#include "data/pg_pool.h"
#include "data/pg_result.h"

#include <QVariantList>
#include <QVariantMap>

WorkOrderService::WorkOrderService(QObject *parent)
    : QObject(parent)
{
}

void WorkOrderService::setCurrentUser(const QString &user)
{
    if (m_currentUser == user)
        return;
    m_currentUser = user;
    emit currentUserChanged();
    reloadCounts();
}

bool WorkOrderService::legalTransition(ip::WorkOrderState from, ip::WorkOrderState to) const
{
    // 转移表：只允许列出的路径，其余一律拒绝。
    // 用查表而不是 if-else 链 —— 加新状态时只需改这张表，且容易单测。
    switch (from) {
    case ip::WorkOrderState::Draft:
        return to == ip::WorkOrderState::Released || to == ip::WorkOrderState::Closed;
    case ip::WorkOrderState::Released:
        return to == ip::WorkOrderState::InProgress || to == ip::WorkOrderState::Closed;
    case ip::WorkOrderState::InProgress:
        return to == ip::WorkOrderState::Done || to == ip::WorkOrderState::Released;
    case ip::WorkOrderState::Done:
        return to == ip::WorkOrderState::Closed || to == ip::WorkOrderState::InProgress;
    case ip::WorkOrderState::Closed:
        return false;   // 终态
    }
    return false;
}

// ---- 统计 -------------------------------------------------------------------

void WorkOrderService::reloadCounts()
{
    if (!m_pool)
        return;

    auto leaseResult = m_pool->acquire(std::chrono::milliseconds(200));
    if (!leaseResult)
        return;
    auto lease = leaseResult.take();

    auto r = lease->exec(QStringLiteral(
        "SELECT count(*) FILTER (WHERE state IN (1,2)), "
        "       count(*) FILTER (WHERE assignee = $1 AND state IN (1,2)) "
        "FROM app.work_order"),
        {m_currentUser});

    if (!r || r.value().rowCount() == 0)
        return;

    const int open = r.value().toInt(0, 0);
    const int mine = r.value().toInt(0, 1);

    if (open != m_openCount || mine != m_myCount) {
        m_openCount = open;
        m_myCount = mine;
        emit countsChanged();
    }
}

int WorkOrderService::openCount() const { return m_openCount; }
int WorkOrderService::myCount() const { return m_myCount; }

// ---- 报警转工单 -------------------------------------------------------------

bool WorkOrderService::createFromAlarm(qint64 alarmId, const QString &title)
{
    if (!m_pool)
        return false;

    auto leaseResult = m_pool->acquire();
    if (!leaseResult) {
        qCWarning(ip::lcAlarm) << "createFromAlarm:" << leaseResult.error().message;
        return false;
    }
    auto lease = leaseResult.take();

    // 工单号：先插入拿 identity id，再用 id 拼出可读编号。
    // 不用额外的 sequence —— identity 本身就是序列，多一个会带来两个真相源。
    // 同一事务里写工单 + 审计，保证"有工单必有记录"。
    ip::PgConnection::Transaction tx(*lease);
    if (!tx.begin())
        return false;

    auto r = lease->exec(QStringLiteral(R"SQL(
INSERT INTO app.work_order (code, alarm_id, title, state, version)
VALUES ('TMP-' || gen_random_uuid()::text, $1, $2, $3, 0)
RETURNING id
)SQL"),
        {alarmId, title, static_cast<int>(ip::WorkOrderState::Released)});

    if (!r || r.value().rowCount() == 0) {
        tx.rollback();
        qCWarning(ip::lcAlarm) << "createFromAlarm insert failed:"
                           << (r ? QStringLiteral("no rows") : r.error().message);
        return false;
    }

    const qint64 id = r.value().toLongLong(0, 0);
    const QString code = QStringLiteral("WO-%1-%2")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd")))
                             .arg(id, 4, 10, QLatin1Char('0'));

    auto upd = lease->exec(
        QStringLiteral("UPDATE app.work_order SET code = $1 WHERE id = $2"), {code, id});
    if (!upd) {
        tx.rollback();
        return false;
    }

    auto audit = lease->exec(QStringLiteral(R"SQL(
INSERT INTO audit.operation_log (actor, action, entity, entity_id, after)
VALUES ($1, 'work_order.create', 'work_order', $2, $3::jsonb)
)SQL"),
        {m_currentUser, id,
         QStringLiteral(R"({"alarmId":%1,"code":"%2"})").arg(alarmId).arg(code)});

    if (!audit) {
        tx.rollback();
        return false;
    }

    if (!tx.commit())
        return false;

    qCInfo(ip::lcAlarm) << "work order created:" << code;
    reloadCounts();
    return true;
}

// ---- 抢单：SKIP LOCKED ------------------------------------------------------

qint64 WorkOrderService::claimNext()
{
    if (!m_pool) {
        emit claimFailed(QStringLiteral("数据库未连接"));
        return -1;
    }

    auto leaseResult = m_pool->acquire();
    if (!leaseResult) {
        emit claimFailed(leaseResult.error().message);
        return -1;
    }
    auto lease = leaseResult.take();

    ip::PgConnection::Transaction tx(*lease);
    if (!tx.begin()) {
        emit claimFailed(QStringLiteral("事务开启失败"));
        return -1;
    }

    // 核心 SQL：SKIP LOCKED
    //
    // 为什么不用简单的 UPDATE ... WHERE assignee IS NULL LIMIT 1？
    //   两个客户端同时执行，都读到同一行（assignee IS NULL），
    //   都 UPDATE 成功 —— 后写的覆盖先写的，工单被"抢走"。
    //
    // 为什么不用 SELECT ... FOR UPDATE？
    //   第一个事务锁住行后，第二个会阻塞等待，直到第一个提交。
    //   界面上表现为"点了没反应"，用户会重复点。
    //
    // SKIP LOCKED 的语义：跳过别人锁住的行，直接给我一行可用的。
    //   多人并发抢单时各拿各的，零阻塞、零重复。
    auto r = lease->exec(QStringLiteral(R"SQL(
UPDATE app.work_order
   SET assignee = $1,
       state = $2,
       version = version + 1,
       updated_at = now()
 WHERE id = (
     SELECT id FROM app.work_order
      WHERE assignee IS NULL AND state = $3
      ORDER BY created_at
      LIMIT 1
      FOR UPDATE SKIP LOCKED
 )
RETURNING id, code
)SQL"),
        {m_currentUser,
         static_cast<int>(ip::WorkOrderState::InProgress),
         static_cast<int>(ip::WorkOrderState::Released)});

    if (!r) {
        tx.rollback();
        emit claimFailed(r.error().message);
        return -1;
    }

    if (r.value().rowCount() == 0) {
        tx.rollback();
        emit claimFailed(QStringLiteral("没有可领取的工单"));
        return -1;
    }

    const qint64 id = r.value().toLongLong(0, 0);
    const QString code = r.value().text(0, 1);

    lease->exec(QStringLiteral(R"SQL(
INSERT INTO audit.operation_log (actor, action, entity, entity_id)
VALUES ($1, 'work_order.claim', 'work_order', $2)
)SQL"), {m_currentUser, id});

    if (!tx.commit()) {
        emit claimFailed(QStringLiteral("提交失败"));
        return -1;
    }

    qCInfo(ip::lcAlarm) << "claimed work order" << code << "by" << m_currentUser;
    emit claimed(id, code);
    reloadCounts();
    return id;
}

// ---- 状态流转（乐观锁） -----------------------------------------------------

bool WorkOrderService::transition(qint64 workOrderId, int newState)
{
    if (!m_pool)
        return false;

    auto leaseResult = m_pool->acquire();
    if (!leaseResult)
        return false;
    auto lease = leaseResult.take();

    // 先读当前状态与版本
    auto cur = lease->exec(
        QStringLiteral("SELECT state, version, assignee FROM app.work_order WHERE id = $1"),
        {workOrderId});
    if (!cur || cur.value().rowCount() == 0) {
        emit transitionFailed(QStringLiteral("工单不存在"));
        return false;
    }

    const auto from = static_cast<ip::WorkOrderState>(cur.value().toInt(0, 0));
    const int version = cur.value().toInt(0, 1);
    const auto to = static_cast<ip::WorkOrderState>(newState);

    if (!legalTransition(from, to)) {
        emit transitionFailed(QStringLiteral("非法状态转移：%1 → %2")
                                  .arg(QString::fromLatin1(ip::workOrderStateName(from)),
                                       QString::fromLatin1(ip::workOrderStateName(to))));
        return false;
    }

    // 乐观锁：版本必须匹配
    auto r = lease->exec(QStringLiteral(R"SQL(
UPDATE app.work_order
   SET state = $1, version = version + 1, updated_at = now()
 WHERE id = $2 AND version = $3
RETURNING id
)SQL"), {newState, workOrderId, version});

    if (!r) {
        emit transitionFailed(r.error().message);
        return false;
    }

    if (r.value().rowCount() == 0) {
        emit transitionFailed(QStringLiteral("工单已被他人修改，请刷新"));
        return false;
    }

    reloadCounts();
    return true;
}

// ---- 查询 -------------------------------------------------------------------

namespace {
QVariantList rowsToMaps(const ip::PgResult &res)
{
    QVariantList out;
    out.reserve(res.rowCount());
    for (int i = 0; i < res.rowCount(); ++i) {
        QVariantMap m;
        m.insert(QStringLiteral("id"), res.toLongLong(i, 0));
        m.insert(QStringLiteral("code"), res.text(i, 1));
        m.insert(QStringLiteral("title"), res.text(i, 2));
        m.insert(QStringLiteral("assignee"), res.text(i, 3));
        m.insert(QStringLiteral("state"), res.toInt(i, 4));
        m.insert(QStringLiteral("stateText"),
                 QString::fromLatin1(ip::workOrderStateName(
                     static_cast<ip::WorkOrderState>(res.toInt(i, 4)))));
        m.insert(QStringLiteral("createdAt"), res.toDateTime(i, 5));
        out.append(m);
    }
    return out;
}
} // namespace

QVariantList WorkOrderService::listOpen(int limit)
{
    QVariantList out;
    if (!m_pool)
        return out;

    auto leaseResult = m_pool->acquire();
    if (!leaseResult)
        return out;
    auto lease = leaseResult.take();

    auto r = lease->exec(QStringLiteral(
        "SELECT id, code, title, COALESCE(assignee,''), state, created_at "
        "FROM app.work_order WHERE state IN (1,2) "
        "ORDER BY created_at DESC LIMIT $1"), {limit});

    return r ? rowsToMaps(r.value()) : out;
}

QVariantList WorkOrderService::listMine(int limit)
{
    QVariantList out;
    if (!m_pool)
        return out;

    auto leaseResult = m_pool->acquire();
    if (!leaseResult)
        return out;
    auto lease = leaseResult.take();

    auto r = lease->exec(QStringLiteral(
        "SELECT id, code, title, COALESCE(assignee,''), state, created_at "
        "FROM app.work_order WHERE assignee = $1 AND state IN (1,2,3) "
        "ORDER BY updated_at DESC LIMIT $2"), {m_currentUser, limit});

    return r ? rowsToMaps(r.value()) : out;
}

