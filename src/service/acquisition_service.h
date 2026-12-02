#pragma once

// AcquisitionService —— 采集调度与样本聚合
//
// 线程模型（面试要能画出来）：
//
//   ┌──────────────┐  samplesReady(queued)  ┌────────────────┐
//   │ 采集线程 #1   │ ─────────────────────► │ SPSC 环（每设备）│
//   ├──────────────┤                        ├────────────────┤
//   │ 采集线程 #2   │ ─────────────────────► │ SPSC 环（每设备）│
//   ├──────────────┤                        ├────────────────┤
//   │ ...          │                        │ ...            │
//   └──────────────┘                        └───────┬────────┘
//                                                   │ popBatch（逐个排空）
//                                                   ▼
//   ┌────────────────────────────────────────────────────┐
//   │ 聚合定时器（GUI 线程，30Hz）                          │
//   │ 批量取 → 合并成快照 → 发 snapshotReady(QVector<Sample>)│
//   └────────────────────────────────────────────────────┘
//
// 为什么每台设备一个环，而不是共用一个（这是踩过的坑）：
//   SPSC 的前提是"单生产者"。最初我用了 12 个采集线程共享一个 SPSC 环，
//   结果 head 指针被 12 个线程并发推进，计数错乱、样本丢失。
//   正确做法是每设备一个 SPSC 环 —— 生产者数量与环数量一一对应，
//   聚合器（唯一消费者）轮流排空。这样既保住了无锁，又不违反 SPSC 约束。
//   （如果坚持共享，就必须用 MPSC 队列或加锁，代价是采集线程可能被阻塞。）
//
// 为什么这样设计：
//   1. 采集线程绝不碰 UI：只往无锁环里写，零阻塞。
//   2. 30Hz 而不是逐点通知：1200 样本/秒 → 30 次信号/秒，
//      GUI 事件循环压力降低 40 倍。
//   3. 环形缓冲满时丢弃最旧数据并计数，界面上能看到"丢弃 N 条"，
//      而不是静默丢数据（工业现场必须知道数据完整性）。

#include "core/domain.h"
#include "core/ring_buffer.h"
#include "protocol/protocol_driver.h"

#include <QHash>
#include <QObject>
#include <QVector>
#include <atomic>
#include <memory>
#include <vector>

class QThread;
class QTimer;

namespace ip {

class SampleWriter;

// 一台设备的采集配置
struct DeviceConfig {
    DeviceId id;
    QString code;
    QString name;
    QString url;                  // "modbus-tcp://127.0.0.1:5020" 或 "sim://"
    int unitId = 1;
    QVector<TagAddress> tags;
};

// 聚合后的快照：tagId → 最新值
struct SnapshotEntry {
    TagId tagId;
    double value = 0.0;
    Quality quality = Quality::Good;
    QDateTime ts;
};

struct AcquisitionStats {
    quint64 samplesIn = 0;
    quint64 samplesDropped = 0;
    quint64 snapshotsEmitted = 0;
    int bufferBacklog = 0;
};

class AcquisitionService : public QObject
{
    Q_OBJECT

public:
    explicit AcquisitionService(QObject *parent = nullptr);
    ~AcquisitionService() override;

    // 添加一台设备并启动其采集线程
    Status addDevice(const DeviceConfig &config);
    void removeAllDevices();

    // 开始/停止轮询（连接已在 addDevice 时建立）
    void start();
    void stop();

    bool isRunning() const { return m_running; }

    // 聚合频率（Hz），默认 30
    void setSnapshotHz(int hz);
    int snapshotHz() const { return m_snapshotHz; }

    // 落库：注入 writer 后，每帧快照的原始样本也会入队。
    // 传 nullptr 表示只采集不落库（离线演示模式）。
    void setWriter(SampleWriter *writer) { m_writer = writer; }
    SampleWriter *writer() const { return m_writer; }

    AcquisitionStats stats() const;

    // 设备连接状态（供界面显示）
    QVector<ConnState> deviceStates() const;

signals:
    // 聚合后的快照：每 1/30 秒一次，包含所有设备的最新值
    void snapshotReady(QVector<ip::SnapshotEntry> entries);

    // 单台设备状态变化
    void deviceStateChanged(ip::DeviceId deviceId, ip::ConnState state, const QString &reason);

    void errorOccurred(const QString &message);

private:
    struct DeviceRuntime;

    void onDriverSamples(DeviceRuntime *rt, QVector<Sample> batch);
    void emitSnapshot();
    void drainBuffers();

    // 用 std::vector 而不是 QVector：Qt5 的 QVector 要求元素可拷贝，
    // 而 unique_ptr 只能移动。std::vector 配合 emplace_back/push_back 即可。
    std::vector<std::unique_ptr<DeviceRuntime>> m_devices;
    QTimer *m_snapshotTimer = nullptr;
    int m_snapshotHz = 30;
    bool m_running = false;

    // 全局丢弃计数：各设备环的丢弃数累加（由聚合器在 GUI 线程汇总）
    std::atomic<quint64> m_totalDropped{0};
    int m_bufferBacklog = 0;   // 各环积压总和，GUI 线程写

    // 最新值表：tagId.value → 最新样本。
    // 只在 GUI 线程访问（drainBuffer / emitSnapshot 都在定时器回调里）。
    QHash<qint64, SnapshotEntry> m_latest;

    // 统计：由多个采集线程并发写，必须是原子
    std::atomic<quint64> m_samplesIn{0};
    quint64 m_snapshotsEmitted = 0;

    SampleWriter *m_writer = nullptr;
};

} // namespace ip

Q_DECLARE_METATYPE(ip::SnapshotEntry)
Q_DECLARE_METATYPE(QVector<ip::SnapshotEntry>)
