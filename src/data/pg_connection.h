#pragma once

// PgConnection —— 单条 libpq 连接的封装
//
// 线程契约（面试必答）：
//   PGconn 不是线程安全的，一条连接同一时刻只能被一个线程使用。
//   本类在 debug 下记录创建线程 id，任何跨线程调用都会 assert。
//   连接池（PgPool）保证"借出到归还"期间只有借出线程使用它。
//
// 所有 SQL 一律走参数化（PQexecParams），不用 PQexec 拼字符串 —— 防注入，
// 且让 PostgreSQL 复用执行计划。

#include "core/result.h"

#include <QString>
#include <QVector>
#include <QVariant>
#include <memory>

struct pg_conn;

namespace ip {

class PgConnection
{
public:
    PgConnection() = default;
    ~PgConnection();

    PgConnection(const PgConnection &) = delete;
    PgConnection &operator=(const PgConnection &) = delete;

    // 建立连接。conninfo 由 DbConfig::conninfo() 生成。
    Status open(const QString &conninfo);
    void close();

    bool isOpen() const noexcept;
    // 空闲时探活：SELECT 1，用于连接池健康检查
    bool ping();

    // ---- 参数化查询 ----------------------------------------------------------
    // params 按 $1..$n 顺序绑定。QByteArray 视为 bytea，其余走文本格式。
    Result<class PgResult> exec(const QString &sql, const QVector<QVariant> &params = {});

    // 便捷：期望恰好一行的查询
    Result<QVariantMap> queryOne(const QString &sql, const QVector<QVariant> &params = {});

    // 执行多语句脚本（DDL / 迁移）。
    // 必须用简单查询协议（PQexec）：扩展协议（PQexecParams）一次只允许一条语句，
    // 迁移脚本里几十条 DDL 会直接报 42601 "无法将多个命令插入到一个准备好的语句"。
    // 注意：本方法不接受参数，只能用于可信来源的脚本（内置 qrc，非用户输入）。
    Status execScript(const QString &script);

    // ---- COPY 批量写入 -------------------------------------------------------
    // 时序数据的最佳写入方式：COPY 的文本协议比多值 INSERT 快一个数量级。
    // 用法：
    //   auto copy = conn.beginCopy("COPY ts.sample(tag_id,ts,value,quality) FROM STDIN");
    //   copy->writeRows(rows);   // 内部按块调用 PQputCopyData
    //   copy->finish();          // PQputCopyEnd + 读回结果
    // CopyWriter 析构时若未 finish，会自动发送中止，避免连接卡在 COPY 状态。
    class CopyWriter
    {
    public:
        CopyWriter(PgConnection &conn, QString copySql);
        ~CopyWriter();
        CopyWriter(const CopyWriter &) = delete;
        CopyWriter &operator=(const CopyWriter &) = delete;

        Status begin();
        // 追加一段已格式化的 COPY 文本（每行以 \n 结尾）
        Status write(const QByteArray &chunk);
        Status finish();
        qint64 rowsWritten() const noexcept { return m_rows; }
        void setRowsWritten(qint64 n) noexcept { m_rows = n; }

    private:
        PgConnection &m_conn;
        QString m_sql;
        bool m_active = false;
        bool m_finished = false;
        qint64 m_rows = 0;
    };

    std::unique_ptr<CopyWriter> beginCopy(const QString &copySql);

    // CopyWriter 需要直接操作底层句柄（PQputCopyData 系列不走 exec()）
    friend class CopyWriter;

    // ---- 事务 ----------------------------------------------------------------
    // RAII：构造 BEGIN，析构时若未 commit 则 ROLLBACK
    // 用法：{ PgTransaction tx(conn); ...; tx.commit(); }
    // 这是"忘记回滚"这一类 bug 的根治办法。
    class Transaction
    {
    public:
        explicit Transaction(PgConnection &conn);
        ~Transaction();
        Transaction(const Transaction &) = delete;
        Transaction &operator=(const Transaction &) = delete;

        Status begin();
        Status commit();
        Status rollback();
        bool isActive() const noexcept { return m_active; }

    private:
        PgConnection &m_conn;
        bool m_active = false;
        bool m_finished = false;
    };

    // 底层句柄，仅在需要 PQcancel / LISTEN 时使用（连接池不暴露它）
    pg_conn *raw() const noexcept { return m_conn; }

    // 把"归属线程"改为当前线程。由 PgPool::acquire 在借出时调用。
    //
    // 为什么需要这个：连接在池初始化线程上建立，但会被借给任意工作线程使用
    // （HistoryService 的线程池、采集写线程）。所有权随租约转移，
    // 所以归属线程必须在借出瞬间重绑 —— 否则 debug 断言会把正常的
    // 跨线程租用误判成违规。真正的违规是"租约还没还就换线程用"，
    // 那种情况仍然会被 assertOwnerThread 抓到。
    void adoptCurrentThread() noexcept;

    QString lastError() const { return m_lastError; }
    QString backendPid() const;

    // 会话级设置：statement_timeout 等
    Status setSessionParam(const QString &name, const QString &value);

private:
    pg_conn *m_conn = nullptr;
    QString m_lastError;
    quintptr m_ownerThread = 0;   // 创建线程 id，debug 下校验
    bool m_inTransaction = false;

    void assertOwnerThread(const char *what) const;
};

} // namespace ip
