#pragma once

// AlarmEngine —— 报警规则评估与状态机
//
// 五态状态机（面试重点）：
//
//   Normal ──条件满足──► Pending ──持续 N 秒──► Active ──确认──► Acked
//     ▲                    │                      │                │
//     │                 条件消失               条件恢复           条件恢复
//     │                    ▼                      ▼                ▼
//     └──────────────── Normal ◄──────────── Cleared ◄─────────── Cleared
//
// 为什么需要 Pending（去抖）：
//   工业信号有噪声。温度在 119.8 / 120.2 之间抖动时，如果直接触发，
//   10 分钟内会产生上百条报警，运维直接关掉告警系统 —— 这比没有报警更危险。
//   Pending 的含义是"条件满足了，但还没持续够时间"，界面上可以显示为黄色，
//   让操作员知道"快出事了"但不会被真正的红色报警淹没。
//
// 回差（deadband）的作用：
//   HighLimit 触发后，如果值回到 threshold 以下就清除，同样会抖动。
//   回差要求值降到 threshold - deadband 才清除，形成一个滞回区。
//
// 线程模型：
//   在 GUI 线程的 30Hz 快照回调里评估（纯内存计算，微秒级）。
//   状态变更通过信号通知 AlarmListModel 与界面。

#include "core/domain.h"
#include "core/result.h"
// SnapshotEntry 定义在这里，槽签名需要完整类型
#include "service/acquisition_service.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QVector>

namespace ip {

class PgPool;

// 规则的运行时状态（内存中，重启后从数据库恢复 Active/Acked 的报警）
struct RuleRuntime {
    AlarmRule rule;
    AlarmState state = AlarmState::Normal;

    // 条件何时首次满足（用于 for-duration 计时）
    QDateTime conditionSince;
    // 当前事件的数据库 id（Active/Acked 时有值，0 表示无对应事件）
    qint64 eventId = 0;
    // 上一次的值（变化率规则需要）
    double lastValue = 0.0;
    QDateTime lastValueAt;
};

class AlarmEngine : public QObject
{
    Q_OBJECT
    // 允许 QML 读取规则数（用于统计卡）
    Q_PROPERTY(int ruleCount READ ruleCount CONSTANT)

public:
    explicit AlarmEngine(QObject *parent = nullptr);
    ~AlarmEngine() override;

    void setPool(PgPool *pool) { m_pool = pool; }
    void bindTo(AcquisitionService *acq);

    // 从数据库加载启用的规则
    bool loadRules();
    int ruleCount() const { return m_rules.size(); }

    // QML：确认报警（乐观锁）
    Q_INVOKABLE bool acknowledge(qint64 eventId, const QString &actor = QStringLiteral("operator"));

    // 统计
    Q_PROPERTY(int activeCount READ activeCount NOTIFY countsChanged)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY countsChanged)
    int activeCount() const;
    int pendingCount() const;

    // 测试用：直接喂一批快照，走与生产完全相同的评估路径。
    // 公开而不是只给测试开后门，是因为将来做"回放历史数据"时也要用。
    void processSnapshot(const QVector<SnapshotEntry> &entries);

signals:
    // 单条报警状态变化（供 AlarmListModel 增量更新）
    void alarmRaised(qint64 eventId, int severity, const QString &ruleName,
                     double value, const QString &tagCode);
    void alarmUpdated(qint64 eventId, int newState);
    void countsChanged();
    void rulesLoaded(int count);

private slots:
    void onSnapshot(const QVector<SnapshotEntry> &entries);

private:
    // 评估单条规则，返回是否应当切换状态
    void evaluate(RuleRuntime &rt, double value, const QDateTime &now);

    // 状态迁移动作
    void enterPending(RuleRuntime &rt, double value, const QDateTime &now);
    void enterActive(RuleRuntime &rt, double value, const QDateTime &now);
    void enterCleared(RuleRuntime &rt, double value, const QDateTime &now);
    void backToNormal(RuleRuntime &rt);

    // 判断条件是否满足（不含去抖）
    bool conditionMet(const RuleRuntime &rt, double value) const;
    // 判断条件是否应当恢复（考虑回差）
    bool conditionRecovered(const RuleRuntime &rt, double value) const;

    bool persistRaise(RuleRuntime &rt, double value, const QDateTime &now);
    bool persistClear(RuleRuntime &rt, const QDateTime &now);

    PgPool *m_pool = nullptr;
    QVector<RuleRuntime> m_rules;
    QHash<qint64, int> m_ruleIndexByTag;      // tagId → m_rules 下标
    QHash<qint64, QString> m_tagCodeCache;    // tagId → 点位编码（用于界面显示）
};

} // namespace ip
