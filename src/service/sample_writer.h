#pragma once

// SampleWriter —— 把采集样本批量落库
//
// 架构（面试重点）：
//
//   采集线程 ×12 ──► 有界队列（QMutex + QWaitCondition）──► 单写线程 ──► COPY
//
//   为什么单写线程：
//     PGconn 非线程安全；COPY 期间连接被独占。多写线程需要多个连接 + 更多锁，
//     而 PostgreSQL 的单表写入本身也是串行的（行锁/页锁），并行收益有限。
//     单写线程 + 攒批是工业时序库的标准做法。
//
//   为什么有界队列：
//     数据库卡住时不能让内存无限增长。队列满了丢弃并计数，
//     界面显示"落库积压"，这是运维必须看到的信号。
//
//   攒批策略（二选一，先到先触发）：
//     * 攒够 2000 条
//     * 距上次提交超过 200ms
//     前者保证高流量下的吞吐，后者保证低流量下的实时性。

#include "core/domain.h"
#include "core/result.h"

#include <QObject>
#include <atomic>
#include <memory>

class QThread;

namespace ip {

class PgConnection;

struct WriterConfig {
    QString conninfo;
    int batchSize = 2000;        // 攒够多少条提交
    int flushIntervalMs = 200;   // 或者多久没提交就强制刷
    int queueCapacity = 200000;  // 有界队列上限（约 3 分钟的 1200 点/秒）
};

struct WriterStats {
    quint64 enqueued = 0;
    quint64 written = 0;
    quint64 dropped = 0;
    int     queueDepth = 0;
    int     batches = 0;
    double  rowsPerSecond = 0.0;
    QString lastError;
};

class SampleWriter : public QObject
{
    Q_OBJECT

public:
    explicit SampleWriter(QObject *parent = nullptr);
    ~SampleWriter() override;

    Status start(const WriterConfig &config);
    // 停止：把队列里剩下的全部写完再退出（不能丢数据）
    void stop();

    // 线程安全：可从任意采集线程调用
    void enqueue(const QVector<Sample> &samples);

    WriterStats stats() const;
    bool isRunning() const { return m_running; }

signals:
    void statsChanged();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::atomic<bool> m_running{false};
};

} // namespace ip
