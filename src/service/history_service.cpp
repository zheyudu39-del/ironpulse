#include "service/history_service.h"

#include "core/logging.h"
#include "data/pg_pool.h"
#include "data/sample_repository.h"

#include <QElapsedTimer>
#include <QMetaObject>
#include <QPointer>
#include <QRunnable>
#include <QThreadPool>

#include <algorithm>

namespace ip {

// 一个查询任务：在 QThreadPool 里执行，结果回投主线程
struct HistoryService::Job : public QRunnable
{
    HistoryService *owner = nullptr;   // 用 QPointer 守卫见 submitJob
    QPointer<HistoryService> ownerGuard;
    int id = 0;
    qint64 tagId = 0;
    int hours = 1;
    int buckets = 300;
    PgPool *pool = nullptr;

    void run() override
    {
        QElapsedTimer t;
        t.start();

        // 池里的每条连接有线程归属断言，所以必须在本线程 acquire
        auto leaseResult = pool->acquire();
        if (!leaseResult) {
            const QString msg = leaseResult.error().message;
            const int rid = id;
            QMetaObject::invokeMethod(ownerGuard, [this, rid, msg]() {
                emit owner->seriesFailed(rid, msg);
            }, Qt::QueuedConnection);
            return;
        }

        auto lease = leaseResult.take();
        SampleRepository repo(*lease);

        TimeRange range;
        range.to = QDateTime::currentDateTimeUtc();
        range.from = range.to.addSecs(-static_cast<qint64>(hours) * 3600);

        auto r = repo.queryDownsampled(TagId{tagId}, range, buckets);
        const qint64 elapsed = t.elapsed();
        const int rid = id;

        if (!r) {
            const QString msg = r.error().message;
            QMetaObject::invokeMethod(ownerGuard, [this, rid, msg]() {
                emit owner->seriesFailed(rid, msg);
            }, Qt::QueuedConnection);
            return;
        }

        // 转成 QVariantList：每个点是 {t, min, max, avg}
        // 用 JS 对象数组而不是扁平数组，QML 侧可读性更好
        QVariantList points;
        points.reserve(r.value().size());
        for (const SeriesPoint &p : r.value()) {
            QVariantMap m;
            m.insert(QStringLiteral("t"), p.ts.toMSecsSinceEpoch());
            m.insert(QStringLiteral("min"), p.minValue);
            m.insert(QStringLiteral("max"), p.maxValue);
            m.insert(QStringLiteral("avg"), p.avgValue);
            m.insert(QStringLiteral("n"), p.count);
            points.append(m);
        }

        QMetaObject::invokeMethod(ownerGuard, [this, rid, points, elapsed]() {
            owner->m_lastQueryMs = elapsed;
            --owner->m_inFlight;
            emit owner->seriesReady(rid, points, elapsed);
            if (owner->m_inFlight.load() == 0)
                emit owner->busyChanged();
        }, Qt::QueuedConnection);
    }
};

HistoryService::HistoryService(QObject *parent)
    : QObject(parent)
{
}

HistoryService::~HistoryService()
{
    // 注意：QThreadPool 里的任务可能还在跑，它们持有 ownerGuard。
    // QPointer 在 owner 析构后会自动变空，invokeMethod 检测到空 context
    // 会直接丢弃调用，不会访问悬空指针。
}

int HistoryService::requestSeries(qint64 tagId, int hours, int buckets)
{
    const int id = m_nextId.fetch_add(1);

    if (!m_pool) {
        emit seriesFailed(id, QStringLiteral("数据库未连接"));
        return id;
    }

    hours = std::max(1, std::min(24 * 365, hours));
    buckets = std::max(10, std::min(5000, buckets));

    auto *job = new Job();
    job->owner = this;
    job->ownerGuard = this;
    job->id = id;
    job->tagId = tagId;
    job->hours = hours;
    job->buckets = buckets;
    job->pool = m_pool;

    if (m_inFlight.fetch_add(1) == 0)
        emit busyChanged();

    submitJob(job);
    return id;
}

void HistoryService::submitJob(Job *job)
{
    // 用全局线程池。Qt 默认 maxThreadCount = CPU 核数，
    // 对"用户拖时间轴"这种场景足够；同时多条查询会自然排队。
    QThreadPool::globalInstance()->start(job);
}

void HistoryService::cancel(int requestId)
{
    QMutexLocker lock(&m_cancelMutex);
    m_cancelled.insert(requestId);
}

} // namespace ip
