// ip_bench —— 性能基准工具（简历数字的唯一来源）
//
// 用法：
//   ip_bench --write            COPY vs 多值 INSERT 写入吞吐对比
//   ip_bench --seed 20000000    造 2000 万行测试数据
//   ip_bench --query            降采样查询耗时（含分区裁剪前后对比）
//   ip_bench --all              全部跑一遍
//
// 输出直接可贴进简历 / BENCHMARKS.md。
// 原则：数字必须是本机实测，面试官会要求现场复现。

#include "core/dbconfig.h"
#include "core/logging.h"
#include "data/migration_runner.h"
#include "data/pg_connection.h"
#include "data/pg_result.h"
#include "data/resources.h"
#include "data/sample_repository.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>

#include <cmath>
#include <cstdio>

using namespace ip;

namespace {

void printHeader(const char *title)
{
    std::printf("\n%s\n", QString(64, QChar('=')).toUtf8().constData());
    std::printf("  %s\n", title);
    std::printf("%s\n\n", QString(64, QChar('=')).toUtf8().constData());
}

QVector<Sample> makeSamples(int count, qint64 baseTagId, const QDateTime &start, int intervalMs)
{
    QVector<Sample> out;
    out.reserve(count);
    for (int i = 0; i < count; ++i) {
        Sample s;
        s.tagId = TagId{baseTagId};
        s.ts = start.addMSecs(static_cast<qint64>(i) * intervalMs);
        // 正弦 + 噪声，贴近真实信号
        s.value = 50.0 + 20.0 * std::sin(i * 0.01) + (i % 7) * 0.1;
        s.quality = Quality::Good;
        out.append(s);
    }
    return out;
}

// ---- 写入基准 ----------------------------------------------------------------
int benchWrite(PgConnection &conn)
{
    printHeader("写入吞吐：COPY vs 多值 INSERT");

    SampleRepository repo(conn);
    const int rows = 20000;
    const int batchSize = 2000;
    const QDateTime base = QDateTime::currentDateTimeUtc().addSecs(-86400);

    // 清掉上次基准的数据，避免主键冲突（tag_id = 9001）
    conn.exec(QStringLiteral("DELETE FROM ts.sample WHERE tag_id = 9001"));
    conn.exec(QStringLiteral("DELETE FROM ts.sample WHERE tag_id = 9002"));

    // ---- COPY ----
    QVector<Sample> all;
    all.reserve(rows);
    for (int b = 0; b < rows / batchSize; ++b) {
        all.append(makeSamples(batchSize, 9001, base.addSecs(b * 20), 10));
    }

    QElapsedTimer t;
    t.start();
    qint64 written = 0;
    for (int b = 0; b < rows / batchSize; ++b) {
        QVector<Sample> batch = all.mid(b * batchSize, batchSize);
        auto r = repo.appendBatch(batch);
        if (!r) {
            std::printf("  COPY failed: %s\n", qPrintable(r.error().message));
            return 1;
        }
        written += r.value();
    }
    const qint64 copyMs = t.elapsed();

    // ---- 多值 INSERT ----
    QVector<Sample> all2;
    all2.reserve(rows);
    for (int b = 0; b < rows / batchSize; ++b) {
        all2.append(makeSamples(batchSize, 9002, base.addSecs(b * 20), 10));
    }

    t.restart();
    qint64 written2 = 0;
    for (int b = 0; b < rows / batchSize; ++b) {
        QVector<Sample> batch = all2.mid(b * batchSize, batchSize);
        auto r = repo.appendBatchInsert(batch);
        if (!r) {
            std::printf("  INSERT failed: %s\n", qPrintable(r.error().message));
            return 1;
        }
        written2 += r.value();
    }
    const qint64 insertMs = t.elapsed();

    const double copyRps = copyMs > 0 ? written * 1000.0 / copyMs : 0;
    const double insertRps = insertMs > 0 ? written2 * 1000.0 / insertMs : 0;

    std::printf("  COPY          : %7lld 行 / %6lld ms  =>  %10.0f 行/秒\n",
                written, copyMs, copyRps);
    std::printf("  多值 INSERT   : %7lld 行 / %6lld ms  =>  %10.0f 行/秒\n",
                written2, insertMs, insertRps);
    if (insertRps > 0)
        std::printf("  COPY 相对提速 : %.1fx\n", copyRps / insertRps);

    conn.exec(QStringLiteral("DELETE FROM ts.sample WHERE tag_id IN (9001, 9002)"));
    return 0;
}

// ---- 造数 --------------------------------------------------------------------
int seedData(PgConnection &conn, qint64 targetRows)
{
    printHeader(QStringLiteral("造测试数据：%1 行").arg(targetRows).toUtf8().constData());

    // 造数覆盖最近 7 天，确保这段时间的分区存在
    PartitionManager pm(conn);
    const QDateTime seedStart = QDateTime::currentDateTimeUtc().addSecs(-7LL * 86400);
    const Status partSt = pm.ensureRange(seedStart, QDateTime::currentDateTimeUtc().addDays(40));
    if (!partSt) {
        std::printf("  ensureRange failed: %s\n", qPrintable(partSt.error().message));
        return 1;
    }

    // 先清掉旧的测试数据（tag_id >= 10000 都是造数产生的），再重新生成。
    // 注意不能"有数据就跳过"：之前造的数据可能时间分布不对，直接复用会得到
    // 错误的基准数字。宁可多花 30 秒重造。
    SampleRepository repo(conn);
    auto existing = repo.totalRows();
    if (existing && existing.value() > 0) {
        std::printf("  清理旧的测试数据 %lld 行...\n", existing.value());
        conn.exec(QStringLiteral("DELETE FROM ts.sample WHERE tag_id >= 10000"));
    }

    // 用数据库侧 generate_series 造数：比客户端逐条发快几个数量级。
    // 清理后表是空的，所以 need 就是目标行数。
    const qint64 need = targetRows;
    std::printf("  需要生成 %lld 行，使用 generate_series 在数据库侧生成...\n", need);

    QElapsedTimer t;
    t.start();

    // 分块生成（每块 100 万行），避免单个事务过大导致 WAL 膨胀
    const qint64 chunk = 1000000;
    qint64 done = 0;
    // 数据从 7 天前开始，正好覆盖 --query 的"最近 7 天"窗口
    const QDateTime start = QDateTime::currentDateTimeUtc().addSecs(-7LL * 86400);

    while (done < need) {
        const qint64 n = std::min(chunk, need - done);

        // 在数据库里生成：模拟"单点位高频采样"的真实场景。
        //
        // 设计要点：用少量 tag 但每 tag 密集采样（10Hz × 200 天 ≈ 1.7 亿点/tag）。
        // 这样"最近 1 小时"的查询会命中 3.6 万行原始数据，
        // 分桶聚合的收益才测得出来 —— 稀疏数据下任何查询都是毫秒级，没有区分度。
        //
        // 关键：时间跨度要与查询窗口匹配。
        // 如果数据铺满 200 天，每个 tag 的采样间隔会是分钟级，
        // "最近 1 小时"只命中几十行 —— 测不出聚合开销。
        // 所以让数据集中在"最近 30 天"：200 万行 / 64 tag = 3.1 万行/tag，
        // 30 天 = 259 万秒，间隔约 83 秒。仍偏稀，所以进一步压到 7 天。
        const int tagCount = std::max(1, std::min(64, static_cast<int>(targetRows / 1000)));
        const qint64 rowsPerTag = targetRows / tagCount;
        const qint64 spanDays = 7;                          // 数据集中在最近 7 天
        const qint64 totalSpanMs = spanDays * 86400LL * 1000;
        const qint64 stepMs = std::max<qint64>(1, totalSpanMs / rowsPerTag);

        std::printf("  tag 数 %d，每 tag %lld 行，采样间隔 %lld ms\n",
                    tagCount, rowsPerTag, stepMs);

        const QString sql = QStringLiteral(R"SQL(
INSERT INTO ts.sample (tag_id, ts, value, quality)
SELECT 10000 + mod(i, $5::int) AS tag_id,
       $1::timestamptz + ((div(i, $5::bigint) * $4::bigint) || ' milliseconds')::interval AS ts,
       50 + 20 * sin(i / 500.0) AS value,
       0 AS quality
FROM generate_series($2::bigint, $3::bigint) AS i
)SQL");

        const qint64 from = done;
        const qint64 to = done + n - 1;

        auto r = conn.exec(sql, {start, from, to, stepMs, tagCount});
        if (!r) {
            std::printf("  造数失败：%s\n", qPrintable(r.error().message));
            return 1;
        }
        done += n;
        std::printf("  %6lld / %lld 行  (%.0f s)\n", done, need, t.elapsed() / 1000.0);
    }

    // ANALYZE 让查询计划器有统计信息，否则 EXPLAIN 结果不可信
    conn.exec(QStringLiteral("ANALYZE ts.sample"));

    std::printf("\n  造数完成：%lld 行，用时 %.1f s\n", done, t.elapsed() / 1000.0);
    auto total = repo.totalRows();
    if (total)
        std::printf("  表内总行数：%lld\n", total.value());
    return 0;
}

// ---- 查询基准 ----------------------------------------------------------------
int benchQuery(PgConnection &conn)
{
    printHeader("降采样查询：分区裁剪 + 分桶聚合");

    SampleRepository repo(conn);

    auto total = repo.totalRows();
    if (!total || total.value() == 0) {
        std::printf("  表是空的，先跑 --seed\n");
        return 1;
    }
    std::printf("  表内总行数：%lld\n\n", total.value());

    // 找一个真实存在的 tag
    auto tagRow = conn.exec(QStringLiteral(
        "SELECT tag_id FROM ts.sample GROUP BY tag_id ORDER BY count(*) DESC LIMIT 1"));
    if (!tagRow || tagRow.value().rowCount() == 0) {
        std::printf("  找不到样本\n");
        return 1;
    }
    const qint64 tagId = tagRow.value().toLongLong(0, 0);
    std::printf("  使用 tag_id = %lld\n\n", tagId);

    const QDateTime now = QDateTime::currentDateTimeUtc();

    struct Case { const char *label; int hours; int buckets; };
    const Case cases[] = {
        {"最近 1 小时 / 300 点",   1,   300},
        {"最近 24 小时 / 500 点",  24,  500},
        {"最近 7 天 / 800 点",     168, 800},
        {"最近 30 天 / 1000 点",   720, 1000},
    };

    for (const auto &c : cases) {
        TimeRange range;
        range.from = now.addSecs(-static_cast<qint64>(c.hours) * 3600);
        range.to = now;

        // 预热一次（避免首次调用的连接/计划缓存开销污染数字）
        repo.queryDownsampled(TagId{tagId}, range, c.buckets);

        QElapsedTimer t;
        t.start();
        auto r = repo.queryDownsampled(TagId{tagId}, range, c.buckets);
        const qint64 ms = t.elapsed();

        if (!r) {
            std::printf("  %-24s 失败：%s\n", c.label, qPrintable(r.error().message));
            continue;
        }
        std::printf("  %-24s %6lld ms  返回 %4lld 点\n",
                    c.label, ms, static_cast<long long>(r.value().size()));
    }

    // 对照：不分桶，直接 count
    std::printf("\n  对照：同样时间窗的原始行数\n");
    for (const auto &c : cases) {
        TimeRange range;
        range.from = now.addSecs(-static_cast<qint64>(c.hours) * 3600);
        range.to = now;

        QElapsedTimer t;
        t.start();
        auto cnt = repo.countInRange(TagId{tagId}, range);
        const qint64 ms = t.elapsed();
        if (cnt)
            std::printf("  %-24s %6lld ms  原始 %lld 行\n",
                        c.label, ms, cnt.value());
    }

    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("ip_bench"));
    ip_init_data_resources();

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("IronPulse 性能基准"));
    parser.addHelpOption();

    QCommandLineOption optWrite(QStringLiteral("write"), QStringLiteral("写入吞吐对比"));
    QCommandLineOption optSeed(QStringLiteral("seed"), QStringLiteral("造测试数据"),
                               QStringLiteral("rows"));
    QCommandLineOption optQuery(QStringLiteral("query"), QStringLiteral("查询基准"));
    QCommandLineOption optAll(QStringLiteral("all"), QStringLiteral("全部执行"));
    parser.addOptions({optWrite, optSeed, optQuery, optAll});
    parser.process(app);

    installLogging();
    QLoggingCategory::setFilterRules(QStringLiteral("ip.*.debug=false"));

    const DbConfig cfg = DbConfig::load();
    std::printf("IronPulse bench\n  target: %s\n", qPrintable(cfg.describe()));

    PgConnection conn;
    const Status st = conn.open(cfg.conninfo());
    if (!st) {
        std::printf("  CONNECT FAILED: %s\n", qPrintable(st.error().message));
        return 2;
    }

    // 确保 schema 与分区就绪
    const auto migrations = MigrationRunner::loadEmbedded();
    auto applied = MigrationRunner::apply(conn, migrations);
    if (!applied) {
        std::printf("  MIGRATION FAILED: %s\n", qPrintable(applied.error().message));
        return 3;
    }

    int rc = 0;
    const bool all = parser.isSet(optAll);

    if (all || parser.isSet(optWrite))
        rc |= benchWrite(conn);

    if (parser.isSet(optSeed)) {
        bool ok = false;
        const qint64 rows = parser.value(optSeed).toLongLong(&ok);
        rc |= seedData(conn, ok && rows > 0 ? rows : 20000000LL);
    }

    if (all || parser.isSet(optQuery))
        rc |= benchQuery(conn);

    conn.close();
    shutdownLogging();
    std::printf("\nDONE\n");
    return rc;
}
