#include "data/pg_pool.h"
#include "data/pg_connection.h"

#include "core/logging.h"

namespace ip {

// ---- Lease ------------------------------------------------------------------

PgPool::Lease::Lease(PgPool *pool, std::unique_ptr<PgConnection> conn)
    : m_pool(pool)
    , m_conn(std::move(conn))
{
}

PgPool::Lease::~Lease()
{
    release();
}

PgPool::Lease::Lease(Lease &&other) noexcept
    : m_pool(other.m_pool)
    , m_conn(std::move(other.m_conn))
{
    other.m_pool = nullptr;
}

PgPool::Lease &PgPool::Lease::operator=(Lease &&other) noexcept
{
    if (this != &other) {
        release();
        m_pool = other.m_pool;
        m_conn = std::move(other.m_conn);
        other.m_pool = nullptr;
    }
    return *this;
}

void PgPool::Lease::release()
{
    if (m_conn && m_pool) {
        m_pool->returnConnection(std::move(m_conn));
    }
    m_conn.reset();
    m_pool = nullptr;
}

// ---- PgPool -----------------------------------------------------------------

PgPool::PgPool() = default;

PgPool::~PgPool()
{
    shutdown();
}

Status PgPool::init(const QString &conninfo, int size)//连接池实现
{
    if (size <= 0)
        return makeStatus(ErrorCode::Invalid, QStringLiteral("PgPool::init"),
                          QStringLiteral("池大小必须大于 0"));

    std::lock_guard<std::mutex> lock(m_mutex);//RALL生命周期，函数运行完自动解释
    if (m_initialized)
        return makeStatus(ErrorCode::Internal, QStringLiteral("PgPool::init"),
                          QStringLiteral("池已初始化"));

    m_conninfo = conninfo;
    m_idle.reserve(static_cast<size_t>(size));

    for (int i = 0; i < size; ++i) {
        auto conn = std::make_unique<PgConnection>();
        const Status st = conn->open(conninfo);
        if (!st) {
            // fail-fast：已经建立的连接一并销毁
            m_idle.clear();
            return makeStatus(st.error().code, QStringLiteral("PgPool::init"),
                              QStringLiteral("第 %1 条连接失败：%2").arg(i).arg(st.error().message),
                              st.error().sqlState);
        }
        m_idle.push_back(std::move(conn));
    }

    m_capacity = size;
    m_initialized = true;
    qCInfo(lcData) << "pool initialized with" << size << "connections";
    return Status::ok();
}

Result<PgPool::Lease> PgPool::acquire(std::chrono::milliseconds timeout)
{
    std::unique_lock<std::mutex> lock(m_mutex);

    if (!m_initialized) {
        return makeError<Lease>(ErrorCode::Unavailable, QStringLiteral("PgPool::acquire"),
                                QStringLiteral("连接池未初始化"));
    }
    if (m_shuttingDown) {
        return makeError<Lease>(ErrorCode::Unavailable, QStringLiteral("PgPool::acquire"),
                                QStringLiteral("连接池正在关闭"));
    }

    const bool got = m_cv.wait_for(lock, timeout, [this] {
        return !m_idle.empty() || m_shuttingDown;
    });

    if (!got || m_idle.empty()) {
        return makeError<Lease>(ErrorCode::Timeout, QStringLiteral("PgPool::acquire"),
                                QStringLiteral("等待连接超时（%1 ms）")
                                    .arg(timeout.count()));
    }

    auto conn = std::move(m_idle.back());
    m_idle.pop_back();
    lock.unlock();

    // 健康检查：坏连接直接重建，不把问题传给调用方
    if (!conn->isOpen() || !conn->ping()) {
        qCWarning(lcData) << "discarding unhealthy connection, reconnecting";
        auto fresh = std::make_unique<PgConnection>();
        const Status st = fresh->open(m_conninfo);
        if (!st) {
            // 重建失败：把坏连接还回去占位（数量守恒），并报错
            std::lock_guard<std::mutex> relock(m_mutex);
            m_idle.push_back(std::move(conn));
            return makeError<Lease>(st.error().code, QStringLiteral("PgPool::acquire"),
                                    QStringLiteral("连接重建失败：%1").arg(st.error().message));
        }
        conn = std::move(fresh);
    }

    // 所有权随租约转移：连接可能是在池初始化线程上建立的，
    // 现在交给借出的线程使用，归属必须跟着改，否则 debug 断言误报。
    conn->adoptCurrentThread();

    return Result<Lease>::ok(Lease(this, std::move(conn)));
}

void PgPool::returnConnection(std::unique_ptr<PgConnection> conn)
{
    if (!conn)
        return;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_shuttingDown || !m_initialized) {
        // 关闭中：让 unique_ptr 析构时关闭连接
        conn.reset();
        return;
    }
    m_idle.push_back(std::move(conn));
    m_cv.notify_one();
}

void PgPool::shutdown()
{
    std::vector<std::unique_ptr<PgConnection>> toClose;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_initialized)
            return;
        m_shuttingDown = true;
        toClose = std::move(m_idle);
        m_idle.clear();
        m_initialized = false;
        m_capacity = 0;
    }
    m_cv.notify_all();

    // 在锁外析构（PQfinish 可能阻塞）
    toClose.clear();
    qCInfo(lcData) << "pool shut down";
}

int PgPool::available() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return static_cast<int>(m_idle.size());
}

} // namespace ip
