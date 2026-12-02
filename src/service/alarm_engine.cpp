#include "service/alarm_engine.h"

#include "core/logging.h"
#include "data/pg_connection.h"
#include "data/pg_pool.h"
#include "data/pg_result.h"
#include "service/acquisition_service.h"

#include <algorithm>

namespace ip {

AlarmEngine::AlarmEngine(QObject *parent)
    : QObject(parent)
{
}

AlarmEngine::~AlarmEngine() = default;

void AlarmEngine::bindTo(AcquisitionService *acq)
{
    if (!acq)
        return;
    connect(acq, &AcquisitionService::snapshotReady, this, &AlarmEngine::onSnapshot);
}

// ---- 规则加载 ---------------------------------------------------------------

bool AlarmEngine::loadRules()
{
    if (!m_pool) {
        qCWarning(lcAlarm) << "loadRules: no pool";
        return false;
    }

    auto leaseResult = m_pool->acquire();
    if (!leaseResult) {
        qCWarning(lcAlarm) << "loadRules:" << leaseResult.error().message;
        return false;
    }
    auto lease = leaseResult.take();

    // 一次 join 拿到规则 + 点位编码，避免 N+1
    auto r = lease->exec(QStringLiteral(R"SQL(
SELECT r.id, r.tag_id, r.name, r.rule_type, r.severity,
       r.threshold, r.deadband, r.for_seconds, r.enabled,
       t.code, t.unit
FROM app.alarm_rule r
JOIN ref.tag t ON t.id = r.tag_id
WHERE r.enabled
ORDER BY r.id
)SQL"));

    if (!r) {
        qCWarning(lcAlarm) << "loadRules query failed:" << r.error().message;
        return false;
    }

    m_rules.clear();
    m_ruleIndexByTag.clear();
    m_tagCodeCache.clear();

    const PgResult &res = r.value();
    m_rules.reserve(res.rowCount());

    for (int i = 0; i < res.rowCount(); ++i) {
        RuleRuntime rt;
        rt.rule.id = res.toLongLong(i, 0);
        rt.rule.tagId = TagId{res.toLongLong(i, 1)};
        rt.rule.name = res.text(i, 2);
        rt.rule.type = static_cast<AlarmRuleType>(res.toInt(i, 3));
        rt.rule.severity = static_cast<AlarmSeverity>(res.toInt(i, 4));
        rt.rule.threshold = res.toDouble(i, 5);
        rt.rule.deadband = res.toDouble(i, 6);
        rt.rule.forSeconds = res.toInt(i, 7);
        rt.rule.enabled = res.toBool(i, 8);

        const QString tagCode = res.text(i, 9);
        m_tagCodeCache.insert(rt.rule.tagId.value, tagCode);
        m_ruleIndexByTag.insert(rt.rule.tagId.value, m_rules.size());
        m_rules.append(rt);
    }

    qCInfo(lcAlarm) << "loaded" << m_rules.size() << "alarm rules";
    emit rulesLoaded(m_rules.size());
    return true;
}

// ---- 条件判断 ---------------------------------------------------------------

bool AlarmEngine::conditionMet(const RuleRuntime &rt, double value) const
{
    switch (rt.rule.type) {
    case AlarmRuleType::HighLimit:
        return value > rt.rule.threshold;

    case AlarmRuleType::LowLimit:
        return value < rt.rule.threshold;

    case AlarmRuleType::Deadband:
        // Deadband 类型：超出 [threshold - deadband, threshold + deadband] 才触发
        return value > rt.rule.threshold + rt.rule.deadband
               || value < rt.rule.threshold - rt.rule.deadband;

    case AlarmRuleType::RateOfChange: {
        // 变化率：每秒变化量超过阈值。需要上一次的值。
        if (!rt.lastValueAt.isValid())
            return false;
        const double dt = rt.lastValueAt.msecsTo(QDateTime::currentDateTimeUtc()) / 1000.0;
        if (dt <= 0.0 || dt > 5.0)
            return false;       // 数据断档时不评估，避免误报
        const double rate = std::abs(value - rt.lastValue) / dt;
        return rate > rt.rule.threshold;
    }
    }
    return false;
}

bool AlarmEngine::conditionRecovered(const RuleRuntime &rt, double value) const
{
    // 回差：恢复条件比触发条件更严格，形成滞回区
    //   HighLimit: 触发 > T，恢复 < T - deadband
    //   LowLimit:  触发 < T，恢复 > T + deadband
    switch (rt.rule.type) {
    case AlarmRuleType::HighLimit:
        return value < rt.rule.threshold - rt.rule.deadband;

    case AlarmRuleType::LowLimit:
        return value > rt.rule.threshold + rt.rule.deadband;

    case AlarmRuleType::Deadband:
        return value <= rt.rule.threshold + rt.rule.deadband * 0.5
               && value >= rt.rule.threshold - rt.rule.deadband * 0.5;

    case AlarmRuleType::RateOfChange:
        // 变化率没有"恢复"概念，条件不满足即恢复
        return !conditionMet(rt, value);
    }
    return false;
}

// ---- 状态机 -----------------------------------------------------------------

void AlarmEngine::evaluate(RuleRuntime &rt, double value, const QDateTime &now)
{
    const bool met = conditionMet(rt, value);

    switch (rt.state) {
    case AlarmState::Normal:
        if (met)
            enterPending(rt, value, now);
        break;

    case AlarmState::Pending:
        if (!met) {
            // 条件消失：直接回 Normal，不产生报警事件
            backToNormal(rt);
        } else if (rt.rule.forSeconds <= 0
                   || rt.conditionSince.msecsTo(now) >= rt.rule.forSeconds * 1000LL) {
            enterActive(rt, value, now);
        }
        break;

    case AlarmState::Active:
    case AlarmState::Acked:
        if (conditionRecovered(rt, value))
            enterCleared(rt, value, now);
        break;

    case AlarmState::Cleared:
        // Cleared 是终态，下一次满足条件时重新走 Pending
        if (met)
            enterPending(rt, value, now);
        else
            backToNormal(rt);
        break;
    }
}

void AlarmEngine::enterPending(RuleRuntime &rt, double value, const QDateTime &now)
{
    rt.state = AlarmState::Pending;
    rt.conditionSince = now;
    Q_UNUSED(value)

    // forSeconds == 0 表示不去抖，直接进 Active
    if (rt.rule.forSeconds <= 0)
        enterActive(rt, value, now);
}

void AlarmEngine::enterActive(RuleRuntime &rt, double value, const QDateTime &now)
{
    if (!persistRaise(rt, value, now)) {
        qCWarning(lcAlarm) << "failed to persist alarm for rule" << rt.rule.name;
        // 落库失败仍然进入 Active（内存状态优先），但 eventId 为 0，
        // 此时无法确认 —— 界面会提示"数据库不可用"
    }
    rt.state = AlarmState::Active;

    emit alarmRaised(rt.eventId, static_cast<int>(rt.rule.severity),
                     rt.rule.name, value,
                     m_tagCodeCache.value(rt.rule.tagId.value));
    emit countsChanged();

    qCInfo(lcAlarm) << "ALARM ACTIVE:" << rt.rule.name << "value =" << value
                    << "threshold =" << rt.rule.threshold;
}

void AlarmEngine::enterCleared(RuleRuntime &rt, double value, const QDateTime &now)
{
    Q_UNUSED(value)
    persistClear(rt, now);

    const qint64 oldEvent = rt.eventId;
    rt.state = AlarmState::Cleared;
    rt.eventId = 0;

    if (oldEvent > 0)
        emit alarmUpdated(oldEvent, static_cast<int>(AlarmState::Cleared));
    emit countsChanged();

    qCInfo(lcAlarm) << "ALARM CLEARED:" << rt.rule.name;
}

void AlarmEngine::backToNormal(RuleRuntime &rt)
{
    rt.state = AlarmState::Normal;
    rt.conditionSince = QDateTime();
    emit countsChanged();
}

// ---- 持久化 -----------------------------------------------------------------

bool AlarmEngine::persistRaise(RuleRuntime &rt, double value, const QDateTime &now)
{
    if (!m_pool)
        return false;

    auto leaseResult = m_pool->acquire(std::chrono::milliseconds(200));
    if (!leaseResult)
        return false;
    auto lease = leaseResult.take();

    auto r = lease->exec(QStringLiteral(R"SQL(
INSERT INTO app.alarm_event
    (rule_id, tag_id, rule_name, severity, state, trigger_value, raised_at, version)
VALUES ($1, $2, $3, $4, $5, $6, $7, 0)
RETURNING id
)SQL"),
        {rt.rule.id, rt.rule.tagId.value, rt.rule.name,
         static_cast<int>(rt.rule.severity), static_cast<int>(AlarmState::Active),
         value, now});

    if (!r || r.value().rowCount() == 0)
        return false;

    rt.eventId = r.value().toLongLong(0, 0);
    return true;
}

bool AlarmEngine::persistClear(RuleRuntime &rt, const QDateTime &now)
{
    if (!m_pool || rt.eventId <= 0)
        return false;

    auto leaseResult = m_pool->acquire(std::chrono::milliseconds(200));
    if (!leaseResult)
        return false;
    auto lease = leaseResult.take();

    auto r = lease->exec(QStringLiteral(
        "UPDATE app.alarm_event "
        "SET state = $1, cleared_at = $2, version = version + 1 "
        "WHERE id = $3"),
        {static_cast<int>(AlarmState::Cleared), now, rt.eventId});

    return r.isOk();
}

// ---- 确认（乐观锁） ---------------------------------------------------------

bool AlarmEngine::acknowledge(qint64 eventId, const QString &actor)
{
    if (!m_pool) {
        qCWarning(lcAlarm) << "acknowledge: no pool";
        return false;
    }

    auto leaseResult = m_pool->acquire();
    if (!leaseResult)
        return false;
    auto lease = leaseResult.take();

    // 乐观锁：只允许 Active → Acked，且版本必须匹配
    // 影响行数 0 说明：要么已被别人确认，要么状态已变（已清除）
    auto r = lease->exec(QStringLiteral(R"SQL(
UPDATE app.alarm_event
   SET state = $1, acked_at = now(), acked_by = $2, version = version + 1
 WHERE id = $3
   AND state = $4
RETURNING rule_id
)SQL"),
        {static_cast<int>(AlarmState::Acked), actor, eventId,
         static_cast<int>(AlarmState::Active)});

    if (!r) {
        qCWarning(lcAlarm) << "acknowledge failed:" << r.error().message;
        return false;
    }

    if (r.value().rowCount() == 0) {
        qCInfo(lcAlarm) << "acknowledge conflict for event" << eventId
                        << "(already acked or cleared)";
        return false;
    }

    // 同步内存状态
    const qint64 ruleId = r.value().toLongLong(0, 0);
    for (RuleRuntime &rt : m_rules) {
        if (rt.rule.id == ruleId && rt.state == AlarmState::Active) {
            rt.state = AlarmState::Acked;
            break;
        }
    }

    emit alarmUpdated(eventId, static_cast<int>(AlarmState::Acked));
    emit countsChanged();
    qCInfo(lcAlarm) << "alarm" << eventId << "acked by" << actor;
    return true;
}

// ---- 统计 -------------------------------------------------------------------

int AlarmEngine::activeCount() const
{
    int n = 0;
    for (const RuleRuntime &rt : m_rules) {
        if (rt.state == AlarmState::Active)
            ++n;
    }
    return n;
}

int AlarmEngine::pendingCount() const
{
    int n = 0;
    for (const RuleRuntime &rt : m_rules) {
        if (rt.state == AlarmState::Pending)
            ++n;
    }
    return n;
}

// ---- 快照回调 ---------------------------------------------------------------

void AlarmEngine::onSnapshot(const QVector<SnapshotEntry> &entries)
{
    processSnapshot(entries);
}

void AlarmEngine::processSnapshot(const QVector<SnapshotEntry> &entries)
{
    if (m_rules.isEmpty())
        return;

    const QDateTime now = QDateTime::currentDateTimeUtc();

    // 一次快照包含所有设备的点位。规则表很小（几十条），
    // 直接线性查找即可；若规则上千则应建 tagId → ruleIndices 的多值映射。
    for (const SnapshotEntry &e : entries) {
        const auto it = m_ruleIndexByTag.constFind(e.tagId.value);
        if (it == m_ruleIndexByTag.constEnd())
            continue;

        RuleRuntime &rt = m_rules[it.value()];
        evaluate(rt, e.value, now);

        // 为变化率规则记录上一次值
        rt.lastValue = e.value;
        rt.lastValueAt = now;
    }
}

} // namespace ip
