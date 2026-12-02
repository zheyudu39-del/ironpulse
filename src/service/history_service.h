#pragma once

// HistoryService —— 历史曲线查询（异步）
//
// 为什么必须异步（面试可讲）：
//   30 天窗口的降采样查询在 1600 万行下要 109ms，7 天要 88ms。
//   如果直接在 QML 的按钮回调里同步调用，界面会明显卡顿；
//   更糟的是如果用户拖动时间轴连续触发，UI 会完全失去响应。
//
// 架构：
//   QML 调用 requestSeries(tagId, hours, buckets)
//     → 投递到 QThreadPool（每个任务独占一条池连接）
//     → 查询完成，结果经 QueuedConnection 回主线程
//     → 发出 seriesReady(requestId, points)
//
//   用 requestId 匹配请求与响应，这样用户快速拖动时，
//   旧请求的结果不会覆盖新请求的数据（乱序到达的经典问题）。

#include "core/domain.h"
#include "core/result.h"

#include <QDateTime>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QVariantList>
#include <QVector>

#include <atomic>
#include <memory>

namespace ip {

class PgPool;

struct HistoryPoint {
    QDateTime ts;
    double minValue = 0.0;
    double maxValue = 0.0;
    double avgValue = 0.0;
    qint64 count = 0;
};

class HistoryService : public QObject
{
    Q_OBJECT

public:
    explicit HistoryService(QObject *parent = nullptr);
    ~HistoryService() override;

    void setPool(PgPool *pool) { m_pool = pool; }
    bool isReady() const { return m_pool != nullptr; }

    // QML 调用。返回本次请求的 id，用于匹配 seriesReady。
    // hours: 往前查多少小时；buckets: 期望返回的点数上限
    Q_INVOKABLE int requestSeries(qint64 tagId, int hours, int buckets);

    // 取消某个未完成的请求（用户又拖动了时间轴）
    Q_INVOKABLE void cancel(int requestId);

    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    bool busy() const { return m_inFlight.load() > 0; }

    Q_PROPERTY(qint64 lastQueryMs READ lastQueryMs NOTIFY seriesReady)
    qint64 lastQueryMs() const { return m_lastQueryMs; }

signals:
    // 注意：这里传 QVariantList 而不是 QVector<HistoryPoint>，
    // 因为 QML 侧直接用 JS 数组最方便，且避免额外注册元类型。
    void seriesReady(int requestId, QVariantList points, qint64 elapsedMs);
    void seriesFailed(int requestId, const QString &message);
    void busyChanged();

private:
    struct Job;
    void submitJob(Job *job);

    PgPool *m_pool = nullptr;
    std::atomic<int> m_nextId{1};
    std::atomic<int> m_inFlight{0};
    qint64 m_lastQueryMs = 0;
    // 已取消的请求 id（原子位图太复杂，用 mutex 保护的小集合）
    QSet<int> m_cancelled;
    mutable QMutex m_cancelMutex;
};

} // namespace ip
