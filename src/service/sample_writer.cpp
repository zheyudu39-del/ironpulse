#include "service/sample_writer.h"

#include "core/logging.h"
#include "data/pg_connection.h"
#include "data/sample_repository.h"

#include <QElapsedTimer>
#include <QThread>

#include <condition_variable>
#include <deque>
#include <mutex>

namespace ip {

// ---- 实现：队列 + 写线程 -----------------------------------------------------

struct SampleWriter::Impl {
    WriterConfig config;

    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Sample> queue;
    bool stopping = false;

    QThread *thread = nullptr;
    std::unique_ptr<PgConnection> conn;

    // 统计（写线程写，GUI 线程读 → 原子）
    std::atomic<quint64> enqueued{0};
    std::atomic<quint64> written{0};
    std::atomic<quint64> dropped{0};
    std::atomic<int> batches{0};
    mutable std::mutex errMutex;
    QString lastError;

    // 吞吐统计
    std::atomic<quint64> windowRows{0};
    QElapsedTimer windowTimer;

    void setError(const QString &msg)
    {
        std::lock_guard<std::mutex> lock(errMutex);
        lastError = msg;
    }

    // 从队列取一批（最多 maxCount 条），阻塞到有数据或超时
    int takeBatch(QVector<Sample> &out, int maxCount, int timeoutMs)
    {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                    [this] { return !queue.empty() || stopping; });

        const int n = std::min<int>(maxCount, static_cast<int>(queue.size()));
        out.reserve(n);
        for (int i = 0; i < n; ++i) {
            out.append(queue.front());
            queue.pop_front();
        }
        return n;
    }

    void run()
    {
        QVector<Sample> batch;
        batch.reserve(config.batchSize);

        conn = std::make_unique<PgConnection>();
        const Status st = conn->open(config.conninfo);
        if (!st) {
            setError(QStringLiteral("writer connect failed: %1").arg(st.error().message));
            qCCritical(lcData) << lastError;
            return;
        }
        qCInfo(lcData) << "sample writer connected";

        SampleRepository repo(*conn);
        windowTimer.start();

        QElapsedTimer sinceFlush;
        sinceFlush.start();

        for (;;) {
            const bool draining = [this] {
                std::lock_guard<std::mutex> lock(mutex);
                return stopping && queue.empty();
            }();
            if (draining)
                break;

            // 攒批：够 batchSize 或超时就走
            const int n = takeBatch(batch, config.batchSize, config.flushIntervalMs);
            if (n == 0) {
                if (stopping)
                    break;
                continue;
            }

            auto r = repo.appendBatch(batch);
            if (!r) {
                setError(r.error().message);
                qCWarning(lcData) << "COPY failed:" << r.error().message
                                  << "sqlstate" << r.error().sqlState;
                // 分区不存在是可恢复的：建分区后重试一次
                if (r.error().sqlState == QLatin1String("23514")
                    || r.error().message.contains(QLatin1String("partition"), Qt::CaseInsensitive)) {
                    PartitionManager pm(*conn);
                    if (pm.ensurePartitions(2)) {
                        auto retry = repo.appendBatch(batch);
                        if (retry) {
                            written.fetch_add(static_cast<quint64>(batch.size()));
                            windowRows.fetch_add(static_cast<quint64>(batch.size()));
                        }
                    }
                }
            } else {
                written.fetch_add(static_cast<quint64>(r.value()));
                windowRows.fetch_add(static_cast<quint64>(r.value()));
                batches.fetch_add(1);
            }

            batch.clear();
            sinceFlush.restart();
        }

        qCInfo(lcData) << "sample writer exiting, total written"
                       << written.load() << "dropped" << dropped.load();
    }
};

// ---- SampleWriter -----------------------------------------------------------

SampleWriter::SampleWriter(QObject *parent)
    : QObject(parent)
    , m_impl(std::make_unique<Impl>())
{
}

SampleWriter::~SampleWriter()
{
    stop();
}

Status SampleWriter::start(const WriterConfig &config)
{
    if (m_running.load())
        return makeStatus(ErrorCode::Internal, QStringLiteral("SampleWriter::start"),
                          QStringLiteral("已在运行"));

    m_impl->config = config;
    m_impl->stopping = false;
    m_impl->thread = new QThread(this);
    m_impl->thread->setObjectName(QStringLiteral("sample-writer"));

    // 关键：receiver 必须是**写线程里的对象**，不能是 `this`（主线程）。
    // 否则 AutoConnection 判定为跨线程 → 排队到主线程 → run() 里的死循环
    // 直接把 GUI 事件循环堵死（症状：窗口显示但完全无响应，定时器不触发）。
    //
    // 这里用 Qt::DirectConnection 强制在新线程的 started 回调里同步执行 ——
    // started 信号本身就是由新线程发出的，Direct 意味着"就在该线程跑"。
    Impl *impl = m_impl.get();
    QObject::connect(m_impl->thread, &QThread::started, m_impl->thread,
                     [impl]() { impl->run(); },
                     Qt::DirectConnection);
    QObject::connect(m_impl->thread, &QThread::finished, this, [this]() {
        m_running.store(false);
        emit statsChanged();
    });

    m_impl->thread->start();
    m_running.store(true);
    qCInfo(lcData) << "sample writer started, batch" << config.batchSize
                   << "flush" << config.flushIntervalMs << "ms";
    return Status::ok();
}

void SampleWriter::stop()
{
    if (!m_impl->thread)
        return;

    {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        m_impl->stopping = true;
    }
    m_impl->cv.notify_all();

    m_impl->thread->quit();
    if (!m_impl->thread->wait(10000))
        qCWarning(lcData) << "sample writer did not stop in 10s";

    m_impl->thread->deleteLater();
    m_impl->thread = nullptr;
    m_running.store(false);
}

void SampleWriter::enqueue(const QVector<Sample> &samples)
{
    if (samples.isEmpty())
        return;

    std::lock_guard<std::mutex> lock(m_impl->mutex);

    // 有界队列：满了丢新数据并计数，绝不阻塞采集线程
    const size_t room = static_cast<size_t>(std::max(0, m_impl->config.queueCapacity
                                                          - static_cast<int>(m_impl->queue.size())));
    const size_t accept = std::min(room, static_cast<size_t>(samples.size()));

    for (size_t i = 0; i < accept; ++i)
        m_impl->queue.push_back(samples[static_cast<int>(i)]);

    if (accept < static_cast<size_t>(samples.size())) {
        m_impl->dropped.fetch_add(static_cast<quint64>(samples.size() - accept));
        qCWarning(lcData) << "writer queue full, dropped"
                          << (samples.size() - static_cast<int>(accept)) << "samples";
    }
    m_impl->enqueued.fetch_add(static_cast<quint64>(accept));

    // 解锁后再 notify，避免唤醒的线程立刻阻塞在锁上
    m_impl->cv.notify_one();
}

WriterStats SampleWriter::stats() const
{
    WriterStats s;
    s.enqueued = m_impl->enqueued.load();
    s.written = m_impl->written.load();
    s.dropped = m_impl->dropped.load();
    s.batches = m_impl->batches.load();

    {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        s.queueDepth = static_cast<int>(m_impl->queue.size());
    }
    {
        std::lock_guard<std::mutex> lock(m_impl->errMutex);
        s.lastError = m_impl->lastError;
    }

    const qint64 ms = m_impl->windowTimer.elapsed();
    if (ms > 0) {
        s.rowsPerSecond = static_cast<double>(m_impl->windowRows.load()) * 1000.0
                          / static_cast<double>(ms);
    }
    return s;
}

} // namespace ip
