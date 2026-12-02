#include "viewmodel/alarm_list_model.h"

#include "core/logging.h"
#include "data/pg_connection.h"
#include "data/pg_pool.h"
#include "data/pg_result.h"
#include "service/alarm_engine.h"

#include <algorithm>

AlarmListModel::AlarmListModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int AlarmListModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

QVariant AlarmListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return {};

    const Row &r = m_rows.at(index.row());
    switch (role) {
    case EventIdRole:    return r.eventId;
    case RuleNameRole:   return r.ruleName;
    case TagCodeRole:    return r.tagCode;
    case SeverityRole:   return r.severity;
    case SeverityTextRole:
        return r.severity == 2 ? QStringLiteral("critical")
             : r.severity == 1 ? QStringLiteral("warning")
                               : QStringLiteral("info");
    case StateRole:      return r.state;
    case StateTextRole:
        return QString::fromLatin1(ip::alarmStateName(static_cast<ip::AlarmState>(r.state)));
    case ValueRole:      return r.value;
    case RaisedAtRole:   return r.raisedAt;
    case RaisedAgoRole: {
        const qint64 secs = r.raisedAt.secsTo(QDateTime::currentDateTimeUtc());
        if (secs < 60)   return QStringLiteral("%1s").arg(secs);
        if (secs < 3600) return QStringLiteral("%1m").arg(secs / 60);
        return QStringLiteral("%1h").arg(secs / 3600);
    }
    case AckedByRole:    return r.ackedBy;
    case CanAckRole:     return r.state == static_cast<int>(ip::AlarmState::Active);
    default:             return {};
    }
}

QHash<int, QByteArray> AlarmListModel::roleNames() const
{
    return {
        {EventIdRole,     "eventId"},
        {RuleNameRole,    "ruleName"},
        {TagCodeRole,     "tagCode"},
        {SeverityRole,    "severity"},
        {SeverityTextRole,"severityText"},
        {StateRole,       "state"},
        {StateTextRole,   "stateText"},
        {ValueRole,       "value"},
        {RaisedAtRole,    "raisedAt"},
        {RaisedAgoRole,   "raisedAgo"},
        {AckedByRole,     "ackedBy"},
        {CanAckRole,      "canAck"},
    };
}

int AlarmListModel::activeCount() const
{
    int n = 0;
    for (const Row &r : m_rows) {
        if (r.state == static_cast<int>(ip::AlarmState::Active))
            ++n;
    }
    return n;
}

int AlarmListModel::ackedCount() const
{
    int n = 0;
    for (const Row &r : m_rows) {
        if (r.state == static_cast<int>(ip::AlarmState::Acked))
            ++n;
    }
    return n;
}

void AlarmListModel::bindTo(ip::AlarmEngine *engine)
{
    m_engine = engine;
    if (!m_engine)
        return;

    connect(m_engine, &ip::AlarmEngine::alarmRaised,
            this, &AlarmListModel::onAlarmRaised);
    connect(m_engine, &ip::AlarmEngine::alarmUpdated,
            this, &AlarmListModel::onAlarmUpdated);
}

int AlarmListModel::indexOfEvent(qint64 eventId) const
{
    for (int i = 0; i < m_rows.size(); ++i) {
        if (m_rows.at(i).eventId == eventId)
            return i;
    }
    return -1;
}

bool AlarmListModel::reload()
{
    if (!m_pool)
        return false;

    auto leaseResult = m_pool->acquire();
    if (!leaseResult)
        return false;
    auto lease = leaseResult.take();

    // 只加载"未关闭"的：Pending(1) / Active(2) / Acked(3)
    // 走 idx_alarm_open 部分索引（WHERE state IN (1,2)），代价极低
    auto r = lease->exec(QStringLiteral(R"SQL(
SELECT id, rule_name, tag_id, severity, state, trigger_value,
       raised_at, COALESCE(acked_by, '')
FROM app.alarm_event
WHERE state IN (1, 2, 3)
ORDER BY
    CASE state WHEN 2 THEN 0 WHEN 1 THEN 1 ELSE 2 END,
    raised_at DESC
LIMIT 500
)SQL"));

    if (!r) {
        qCWarning(ip::lcAlarm) << "reload failed:" << r.error().message;
        return false;
    }

    beginResetModel();
    m_rows.clear();

    const auto &res = r.value();
    m_rows.reserve(res.rowCount());
    for (int i = 0; i < res.rowCount(); ++i) {
        Row row;
        row.eventId = res.toLongLong(i, 0);
        row.ruleName = res.text(i, 1);
        row.tagCode = QStringLiteral("#%1").arg(res.toLongLong(i, 2));
        row.severity = res.toInt(i, 3);
        row.state = res.toInt(i, 4);
        row.value = res.toDouble(i, 5);
        row.raisedAt = res.toDateTime(i, 6);
        row.ackedBy = res.text(i, 7);
        m_rows.append(row);
    }
    endResetModel();

    emit countChanged();
    qCInfo(ip::lcAlarm) << "loaded" << m_rows.size() << "open alarms";
    return true;
}

void AlarmListModel::onAlarmRaised(qint64 eventId, int severity, const QString &ruleName,
                                   double value, const QString &tagCode)
{
    // 已存在则只更新（可能因去抖重入）
    const int existing = indexOfEvent(eventId);
    if (existing >= 0) {
        m_rows[existing].state = static_cast<int>(ip::AlarmState::Active);
        m_rows[existing].value = value;
        const QModelIndex idx = index(existing, 0);
        emit dataChanged(idx, idx, {StateRole, StateTextRole, ValueRole, CanAckRole});
        emit countChanged();
        return;
    }

    // 新报警插到最前面（最新的在最上面）
    beginInsertRows(QModelIndex(), 0, 0);
    Row row;
    row.eventId = eventId;
    row.ruleName = ruleName;
    row.tagCode = tagCode;
    row.severity = severity;
    row.state = static_cast<int>(ip::AlarmState::Active);
    row.value = value;
    row.raisedAt = QDateTime::currentDateTimeUtc();
    m_rows.prepend(row);
    endInsertRows();

    emit countChanged();
}

void AlarmListModel::onAlarmUpdated(qint64 eventId, int newState)
{
    const int row = indexOfEvent(eventId);
    if (row < 0)
        return;

    m_rows[row].state = newState;

    const QModelIndex idx = index(row, 0);
    emit dataChanged(idx, idx, {StateRole, StateTextRole, CanAckRole, AckedByRole});
    emit countChanged();
}

bool AlarmListModel::acknowledge(int row)
{
    if (row < 0 || row >= m_rows.size() || !m_engine)
        return false;

    const qint64 eventId = m_rows.at(row).eventId;
    if (eventId <= 0)
        return false;

    // 交给引擎处理（含乐观锁与内存状态同步），
    // 成功后引擎会发 alarmUpdated，模型再更新对应行
    return m_engine->acknowledge(eventId);
}
