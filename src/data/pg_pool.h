#pragma once

// PgPool —— 固定大小的连接池
//
// 设计（面试可讲）：
//   * 每条连接有"归属线程"，借出后只能由借出线程使用（PGconn 非线程安全）
//   * Lease 是 RAII 租约：析构自动归还，杜绝"忘记还连接"导致的池饥饿
//   * 归还时做健康检查（PQstatus），坏连接丢弃并重建
//   * 借不到连接时阻塞等待（带超时），而不是无限新建 —— 新建连接会让
//     PostgreSQL 的 max_connections 被打爆，反而全线不可用
//
// 与 QSqlDatabase 的对比（必答题）：
//   QSqlDatabase 的连接名是全局的，跨线程用同一连接会直接崩溃且难以定位；
//   本池用编译期强制的 Lease + debug 断言，把"用错"变成"编译不过/立刻崩在断言"。

#include "core/result.h"

#include <QString>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <vector>

namespace ip {

class PgConnection;

class PgPool
{
public:
    // Lease：RAII 租约。移动语义保证所有权唯一，不可拷贝。
    class Lease
    {
    public:
        Lease() = default;
        Lease(PgPool *pool, std::unique_ptr<PgConnection> conn);
        ~Lease();

        Lease(const Lease &) = delete;
        Lease &operator=(const Lease &) = delete;
        Lease(Lease &&other) noexcept;
        Lease &operator=(Lease &&other) noexcept;

        PgConnection *operator->() const noexcept { return m_conn.get(); }
        PgConnection &operator*() const noexcept { return *m_conn; }
        PgConnection *get() const noexcept { return m_conn.get(); }
        bool valid() const noexcept { return m_conn != nullptr; }
        explicit operator bool() const noexcept { return valid(); }

        // 提前归还（不等析构）
        void release();

    private:
        PgPool *m_pool = nullptr;
        std::unique_ptr<PgConnection> m_conn;
    };

    PgPool();
    // 析构必须定义在 .cpp：成员 vector<unique_ptr<PgConnection>> 在头文件里
    // 只有 PgConnection 的前向声明，内联析构会导致 "can't delete an incomplete type"
    ~PgPool();
    PgPool(const PgPool &) = delete;
    PgPool &operator=(const PgPool &) = delete;

    // 建立 size 条连接。任何一条失败则整体失败（fail-fast，避免半残状态）
    Status init(const QString &conninfo, int size);

    // 借一条连接，最多等 timeout。池未初始化或等待超时返回错误。
    Result<Lease> acquire(std::chrono::milliseconds timeout = std::chrono::seconds(5));

    void shutdown();
    bool isInitialized() const noexcept { return m_initialized; }

    int capacity() const noexcept { return m_capacity; }
    int available() const;   // 当前空闲连接数（仅用于展示/调试）

    // 连接串，供需要新建独立连接时使用（如 LISTEN 专用连接，不进池）
    QString conninfo() const { return m_conninfo; }

private:
    void returnConnection(std::unique_ptr<PgConnection> conn);

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::vector<std::unique_ptr<PgConnection>> m_idle;
    QString m_conninfo;
    int m_capacity = 0;
    bool m_initialized = false;
    bool m_shuttingDown = false;
};

} // namespace ip
