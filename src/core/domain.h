#pragma once

// 领域值类型 —— 纯数据，无 QObject，无 IO，可脱离 Qt GUI 单测
//
// 设计要点（面试可讲）：
//   * 强类型 ID（TagId / DeviceId）防止参数串位 —— 把 int 传给另一个 int 参数是经典 bug
//   * 质量码用 enum class 而不是裸 int，避免魔法数字
//   * Sample 是 POD，可以安全跨线程按值传递

#include <QDateTime>
#include <QString>
#include <QVector>
#include <cstdint>

namespace ip {

// ---- 强类型 ID --------------------------------------------------------------
template <typename Tag, typename Rep = qint64>
struct StrongId {
    Rep value = 0;
    bool operator==(const StrongId &o) const noexcept { return value == o.value; }
    bool operator!=(const StrongId &o) const noexcept { return value != o.value; }
    bool operator<(const StrongId &o) const noexcept { return value < o.value; }
    bool isValid() const noexcept { return value > 0; }
};

struct DeviceIdTag {};
struct TagIdTag {};
struct AlarmIdTag {};
struct WorkOrderIdTag {};

using DeviceId    = StrongId<DeviceIdTag>;
using TagId       = StrongId<TagIdTag>;
using AlarmId     = StrongId<AlarmIdTag>;
using WorkOrderId = StrongId<WorkOrderIdTag>;

// ---- 数据质量 ----------------------------------------------------------------
// OPC 风格的质量码：Good 表示采集成功且未越界
enum class Quality : quint8 {
    Good    = 0,   // 正常
    Uncertain = 1, // 设备在线但值可疑（如超量程）
    Bad     = 2,   // 通讯失败 / 超时
};

inline const char *qualityName(Quality q) noexcept
{
    switch (q) {
    case Quality::Good:      return "good";
    case Quality::Uncertain: return "uncertain";
    case Quality::Bad:       return "bad";
    }
    return "unknown";
}

// ---- 设备与点位 --------------------------------------------------------------
struct Device {
    DeviceId id;
    QString code;          // "DEV-001"
    QString name;
    QString protocol;      // "modbus-tcp"
    QString endpoint;      // "127.0.0.1:502" 或 "sim://"
    bool enabled = true;
};

struct Tag {
    TagId id;
    DeviceId deviceId;
    QString code;          // "temp"
    QString name;          // "温度"
    QString unit;          // "°C"
    quint16 registerAddr = 0;
    double scale = 1.0;        // 原始值 × scale + valueOffset = 工程值
    double valueOffset = 0.0;
    double rangeLow = 0.0;
    double rangeHigh = 0.0;
};

// ---- 样本（时序点） ----------------------------------------------------------
// POD：24 字节，可以按值跨线程传递，不涉及堆分配
struct Sample {
    TagId tagId;
    QDateTime ts;      // 注意：QDateTime 不是 POD，但隐式共享，跨线程传值安全
    double value = 0.0;
    Quality quality = Quality::Good;
};

// 降采样后的一个桶
struct Bucket {
    QDateTime ts;
    double minValue = 0.0;
    double maxValue = 0.0;
    double avgValue = 0.0;
    qint64 count = 0;
};

// ---- 报警 -------------------------------------------------------------------
enum class AlarmSeverity : quint8 { Info = 0, Warning = 1, Critical = 2 };

// 五态状态机：Normal → Pending → Active → Acked → Cleared
// Pending 是"去抖"的关键：条件持续 N 秒才真正触发，避免抖动刷屏
enum class AlarmState : quint8 {
    Normal = 0,
    Pending,
    Active,
    Acked,
    Cleared,
};

inline const char *alarmStateName(AlarmState s) noexcept
{
    switch (s) {
    case AlarmState::Normal:  return "normal";
    case AlarmState::Pending: return "pending";
    case AlarmState::Active:  return "active";
    case AlarmState::Acked:   return "acked";
    case AlarmState::Cleared: return "cleared";
    }
    return "unknown";
}

enum class AlarmRuleType : quint8 {
    HighLimit = 0,   // 高于阈值
    LowLimit,        // 低于阈值
    RateOfChange,    // 变化率超限
    Deadband,        // 回差（由阈值 + 回差共同决定）
};

struct AlarmRule {
    qint64 id = 0;
    TagId tagId;
    QString name;
    AlarmRuleType type = AlarmRuleType::HighLimit;
    AlarmSeverity severity = AlarmSeverity::Warning;
    double threshold = 0.0;
    double deadband = 0.0;         // 回差：触发后要回到 threshold ∓ deadband 才恢复
    int forSeconds = 0;            // 持续时间：条件满足 N 秒才 Active
    bool enabled = true;
};

struct AlarmEvent {
    AlarmId id;
    qint64 ruleId = 0;
    TagId tagId;
    QString ruleName;
    AlarmSeverity severity = AlarmSeverity::Warning;
    AlarmState state = AlarmState::Normal;
    double triggerValue = 0.0;
    QDateTime raisedAt;
    QDateTime ackedAt;
    QDateTime clearedAt;
    QString ackedBy;
    int version = 0;               // 乐观锁
};

// ---- 连接状态机 --------------------------------------------------------------
// Disconnected → Connecting → Online → Reconnecting → Fault
enum class ConnState : quint8 {
    Disconnected = 0,
    Connecting,
    Online,
    Reconnecting,
    Fault,
};

inline const char *connStateName(ConnState s) noexcept
{
    switch (s) {
    case ConnState::Disconnected: return "disconnected";
    case ConnState::Connecting:   return "connecting";
    case ConnState::Online:       return "online";
    case ConnState::Reconnecting: return "reconnecting";
    case ConnState::Fault:        return "fault";
    }
    return "unknown";
}

} // namespace ip
