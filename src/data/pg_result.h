#pragma once

// PgResult —— PGresult* 的 RAII 包装
//
// 这是面试最容易被问、也最容易写错的地方：
//   PQexec* 返回的 PGresult 必须 PQclear，漏一次就是服务端/客户端内存持续增长。
//   真实排障故事：长跑 6 小时后客户端 RSS 从 80MB 涨到 900MB，
//   用 PQresultStatus 计数 + 定时打点定位到一条没有 PQclear 的查询路径。
//
// 本类不可拷贝（PGresult 只有一个所有者），可移动。

#include "core/result.h"

#include <QString>
#include <QVector>
#include <QVariant>

struct pg_result;

namespace ip {

class PgResult
{
public:
    PgResult() = default;
    explicit PgResult(pg_result *raw);   // 接管所有权
    ~PgResult();

    PgResult(const PgResult &) = delete;
    PgResult &operator=(const PgResult &) = delete;
    PgResult(PgResult &&other) noexcept;
    PgResult &operator=(PgResult &&other) noexcept;

    bool isValid() const noexcept { return m_raw != nullptr; }
    pg_result *raw() const noexcept { return m_raw; }

    // 命令是否成功（PGRES_TUPLES_OK / PGRES_COMMAND_OK）
    bool isOk() const;
    // SQLSTATE，例如 "23505" 唯一冲突、"40001" 序列化失败
    QString sqlState() const;
    QString errorMessage() const;

    int rowCount() const;
    int columnCount() const;
    QString columnName(int col) const;
    int columnIndex(const QString &name) const;

    bool isNull(int row, int col) const;
    QString text(int row, int col) const;
    qint64 toLongLong(int row, int col) const;
    int toInt(int row, int col) const;
    double toDouble(int row, int col) const;
    bool toBool(int row, int col) const;
    QDateTime toDateTime(int row, int col) const;

    // 受影响行数（INSERT/UPDATE/DELETE），PGresult 不直接给，用 PQcmdTuples 解析
    qint64 affectedRows() const;

    // 把整个结果集转成 QVariantMap 列表 —— 只在结果集小的时候用（配置类查询）
    QVector<QVariantMap> toMaps() const;

    // 释放（幂等）
    void reset() noexcept;

private:
    pg_result *m_raw = nullptr;
};

// 把 SQLSTATE 映射成我们的错误码（重试策略依赖它）
ErrorCode errorCodeFromSqlState(const QString &sqlState);

// 从 PgResult 构造 AppError
AppError errorFromResult(const PgResult &res, const QString &context);

} // namespace ip
