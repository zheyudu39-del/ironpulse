#pragma once

// SampleRepository —— 时序样本的读写
//
// 写入路径（面试重点）：
//   采集线程 → 攒批队列 → 单写线程 → COPY
//   为什么单写线程：PGconn 非线程安全；且 COPY 期间连接被独占。
//   为什么攒批：逐条 INSERT 每次往返 ~0.2ms，2000 条就是 400ms；
//   COPY 是流式协议，2000 条一次 ~5ms。
//
// 查询路径：
//   历史曲线不能把 100 万个原始点全查回来（内存 + 传输 + 渲染都扛不住）。
//   在数据库侧做分桶聚合（date_trunc + generate_series），
//   保证任意时间窗返回的点数 <= buckets。

#include "core/domain.h"
#include "core/result.h"

#include <QDateTime>
#include <QVector>
#include <memory>

namespace ip {

class PgConnection;

struct TimeRange {
    QDateTime from;
    QDateTime to;
    bool isValid() const { return from.isValid() && to.isValid() && from < to; }
};

// 降采样后的一个点（min/max 保留包络，avg 用于主曲线）
struct SeriesPoint {
    QDateTime ts;
    double minValue = 0.0;
    double maxValue = 0.0;
    double avgValue = 0.0;
    qint64 count = 0;
};

class SampleRepository
{
public:
    explicit SampleRepository(PgConnection &conn);

    // ---- 写入 ---------------------------------------------------------------
    // 单次 COPY 写入一批样本。调用方负责攒批。
    Result<qint64> appendBatch(const QVector<Sample> &samples);

    // 对照实验用：逐条多值 INSERT（性能基准的另一条腿）
    Result<qint64> appendBatchInsert(const QVector<Sample> &samples);

    // ---- 查询 ---------------------------------------------------------------
    // 按时间窗分桶聚合，返回 <= buckets 个点。
    Result<QVector<SeriesPoint>> queryDownsampled(TagId tagId, const TimeRange &range,
                                                  int buckets);

    // 最新一个值
    Result<Sample> latest(TagId tagId);

    // 时间窗内的原始点数（用于界面上显示"共 N 点，已降采样到 M 点"）
    Result<qint64> countInRange(TagId tagId, const TimeRange &range);

    // 整个表的总行数（演示"千万行"用）
    Result<qint64> totalRows();

private:
    PgConnection &m_conn;
};

// ---- 分区管理 ---------------------------------------------------------------
// 时序表按月分区。没有自动建分区，跨月后写入会失败
// （"no partition of relation found for row"）—— 这是生产环境常见事故。
class PartitionManager
{
public:
    explicit PartitionManager(PgConnection &conn);

    // 确保从当前月到未来 months 个月的分区都存在
    Status ensurePartitions(int monthsAhead = 2);

    // 确保覆盖 [from, to] 期间的所有月份分区（含两端）。
    // 造历史数据 / 导入归档时必须用这个，否则写入会报
    // "no partition of relation found for row"。
    Status ensureRange(const QDateTime &from, const QDateTime &to);

    // 列出已有分区
    Result<QStringList> listPartitions();

    // 删除指定月之前的分区（归档用；数据会一起消失，调用方负责先导出）
    Status detachBefore(const QDateTime &cutoff);

private:
    PgConnection &m_conn;
};

} // namespace ip
