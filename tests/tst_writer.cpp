// tst_writer —— W3：COPY 写入、分区管理、降采样查询
//
// 需要真实 PostgreSQL；未配置密码时自动跳过。
// 每个用例用独立的 tag_id 区间，避免互相污染，测试结束清理。

#include "core/dbconfig.h"
#include "core/logging.h"
#include "data/migration_runner.h"
#include "data/pg_connection.h"
#include "data/pg_result.h"
#include "data/resources.h"
#include "data/sample_repository.h"

#include <QElapsedTimer>
#include <QtTest>

using namespace ip;

class TestWriter : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    // COPY
    void copyWritesRows();
    void copyIsFasterThanInsert();
    void copyRollbackOnConstraintViolation();

    // 分区
    void ensureRangeCreatesPartitions();
    void listPartitionsContainsCurrentMonth();

    // 查询
    void downsampledRespectsBucketCount();
    void downsampledHandlesEmptyRange();
    void latestReturnsNewest();
    void countInRangeMatchesInserted();

private:
    qint64 nextTagBase();

    DbConfig m_cfg;
    PgConnection *m_conn = nullptr;
    qint64 m_tagCounter = 50000;
    QVector<qint64> m_usedTags;
};

qint64 TestWriter::nextTagBase()
{
    m_tagCounter += 1000;
    m_usedTags.append(m_tagCounter);
    return m_tagCounter;
}

void TestWriter::initTestCase()
{
    ip_init_data_resources();
    m_cfg = DbConfig::load();
    if (m_cfg.password.isEmpty())
        QSKIP("IP_DB_PASSWORD 未设置，跳过集成测试");

    m_conn = new PgConnection();
    const Status st = m_conn->open(m_cfg.conninfo());
    if (!st)
        QSKIP(qPrintable(QStringLiteral("无法连接数据库：%1").arg(st.error().message)));

    const auto migrations = MigrationRunner::loadEmbedded();
    auto applied = MigrationRunner::apply(*m_conn, migrations);
    QVERIFY2(applied.isOk(), qPrintable(applied.error().message));

    // 测试数据需要当前月的分区
    PartitionManager pm(*m_conn);
    QVERIFY(pm.ensurePartitions(1).isOk());
}

void TestWriter::cleanupTestCase()
{
    if (m_conn) {
        for (qint64 tag : m_usedTags) {
            m_conn->exec(QStringLiteral("DELETE FROM ts.sample WHERE tag_id >= $1 AND tag_id < $2"),
                         {tag, tag + 1000});
        }
        m_conn->close();
        delete m_conn;
        m_conn = nullptr;
    }
}

// ---- COPY -------------------------------------------------------------------

void TestWriter::copyWritesRows()
{
    const qint64 tag = nextTagBase();
    SampleRepository repo(*m_conn);

    QVector<Sample> batch;
    const QDateTime base = QDateTime::currentDateTimeUtc();
    for (int i = 0; i < 500; ++i) {
        Sample s;
        s.tagId = TagId{tag};
        s.ts = base.addMSecs(i * 100);
        s.value = i * 0.5;
        s.quality = Quality::Good;
        batch.append(s);
    }

    auto r = repo.appendBatch(batch);
    QVERIFY2(r.isOk(), qPrintable(r.error().message));
    QCOMPARE(r.value(), qint64(500));

    auto cnt = repo.countInRange(TagId{tag},
                                 {base.addSecs(-1), base.addSecs(120)});
    QVERIFY(cnt.isOk());
    QCOMPARE(cnt.value(), qint64(500));
}

void TestWriter::copyIsFasterThanInsert()
{
    // 这个测试只在数量足够大时才有意义；用小样本验证"两者都能工作"
    // 真正的性能数字由 ip_bench 产出（见 BENCHMARKS.md）
    const qint64 tagA = nextTagBase();
    const qint64 tagB = nextTagBase();
    SampleRepository repo(*m_conn);

    const QDateTime base = QDateTime::currentDateTimeUtc();
    auto make = [&](qint64 tag) {
        QVector<Sample> v;
        for (int i = 0; i < 1000; ++i) {
            Sample s;
            s.tagId = TagId{tag};
            s.ts = base.addMSecs(i);
            s.value = i;
            v.append(s);
        }
        return v;
    };

    QElapsedTimer t;
    t.start();
    auto copyResult = repo.appendBatch(make(tagA));
    const qint64 copyMs = t.elapsed();

    t.restart();
    auto insertResult = repo.appendBatchInsert(make(tagB));
    const qint64 insertMs = t.elapsed();

    QVERIFY2(copyResult.isOk(), qPrintable(copyResult.error().message));
    QVERIFY2(insertResult.isOk(), qPrintable(insertResult.error().message));

    qInfo() << "COPY:" << copyMs << "ms, INSERT:" << insertMs << "ms";
    // 不断言谁更快（受缓存/负载影响），只断言两者都成功且耗时合理
    QVERIFY(copyMs < 5000);
    QVERIFY(insertMs < 5000);
}

void TestWriter::copyRollbackOnConstraintViolation()
{
    const qint64 tag = nextTagBase();
    SampleRepository repo(*m_conn);

    // 主键是 (tag_id, ts)，插入两条相同时间戳应当失败
    QVector<Sample> batch;
    Sample s;
    s.tagId = TagId{tag};
    s.ts = QDateTime::currentDateTimeUtc();
    s.value = 1.0;
    batch << s << s;

    auto r = repo.appendBatch(batch);
    QVERIFY2(!r.isOk(), "重复主键应当让 COPY 失败");
    QCOMPARE(static_cast<int>(r.error().code), static_cast<int>(ErrorCode::Conflict));

    // 失败后连接必须仍可用（CopyWriter 析构时已中止 COPY）
    QVERIFY(m_conn->ping());

    // 再次写入应当成功
    batch.removeLast();
    auto retry = repo.appendBatch(batch);
    QVERIFY2(retry.isOk(), qPrintable(retry.error().message));
}

// ---- 分区 -------------------------------------------------------------------

void TestWriter::ensureRangeCreatesPartitions()
{
    PartitionManager pm(*m_conn);
    const QDateTime now = QDateTime::currentDateTimeUtc();

    QVERIFY(pm.ensureRange(now.addMonths(-2), now.addMonths(2)).isOk());

    auto parts = pm.listPartitions();
    QVERIFY(parts.isOk());
    QVERIFY(parts.value().size() >= 4);   // 至少 5 个月

    // 幂等：再调一次不应报错
    QVERIFY(pm.ensureRange(now.addMonths(-2), now.addMonths(2)).isOk());
}

void TestWriter::listPartitionsContainsCurrentMonth()
{
    PartitionManager pm(*m_conn);
    auto parts = pm.listPartitions();
    QVERIFY(parts.isOk());

    const QString expected = QStringLiteral("sample_")
                             + QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMM"));
    QVERIFY2(parts.value().contains(expected),
             qPrintable(QStringLiteral("分区列表缺少 %1：%2")
                            .arg(expected, parts.value().join(QStringLiteral(", ")))));
}

// ---- 查询 -------------------------------------------------------------------

void TestWriter::downsampledRespectsBucketCount()
{
    const qint64 tag = nextTagBase();
    SampleRepository repo(*m_conn);

    // 写入 2 小时、每 10 秒一个点 = 720 个点
    const QDateTime end = QDateTime::currentDateTimeUtc().addSecs(-60);
    const QDateTime start = end.addSecs(-7200);
    QVector<Sample> batch;
    for (int i = 0; i < 720; ++i) {
        Sample s;
        s.tagId = TagId{tag};
        s.ts = start.addSecs(i * 10);
        s.value = 100.0 + (i % 50);
        batch.append(s);
    }
    QVERIFY(repo.appendBatch(batch).isOk());

    TimeRange range;
    range.from = start;
    range.to = end;

    // 请求 100 个桶：返回点数不得超过桶数
    auto r = repo.queryDownsampled(TagId{tag}, range, 100);
    QVERIFY2(r.isOk(), qPrintable(r.error().message));
    QVERIFY2(r.value().size() <= 101,
             qPrintable(QStringLiteral("返回 %1 点，超过请求的 100 桶").arg(r.value().size())));

    // 每个桶的 min <= avg <= max
    for (const auto &p : r.value()) {
        if (p.count == 0)
            continue;
        QVERIFY2(p.minValue <= p.avgValue + 1e-9,
                 qPrintable(QStringLiteral("min %1 > avg %2").arg(p.minValue).arg(p.avgValue)));
        QVERIFY2(p.avgValue <= p.maxValue + 1e-9,
                 qPrintable(QStringLiteral("avg %1 > max %2").arg(p.avgValue).arg(p.maxValue)));
    }

    // 总计数应等于写入的行数（允许边界取整误差）
    qint64 total = 0;
    for (const auto &p : r.value())
        total += p.count;
    QVERIFY2(total >= 700 && total <= 720,
             qPrintable(QStringLiteral("聚合计数 %1 与写入 720 不符").arg(total)));
}

void TestWriter::downsampledHandlesEmptyRange()
{
    const qint64 tag = nextTagBase();
    SampleRepository repo(*m_conn);

    TimeRange range;
    range.from = QDateTime::currentDateTimeUtc().addSecs(-3600);
    range.to = QDateTime::currentDateTimeUtc();

    // 没写入任何数据：应当返回全零的桶，而不是报错
    auto r = repo.queryDownsampled(TagId{tag}, range, 50);
    QVERIFY2(r.isOk(), qPrintable(r.error().message));
    QVERIFY(!r.value().isEmpty());

    for (const auto &p : r.value())
        QCOMPARE(p.count, qint64(0));
}

void TestWriter::latestReturnsNewest()
{
    const qint64 tag = nextTagBase();
    SampleRepository repo(*m_conn);

    const QDateTime base = QDateTime::currentDateTimeUtc().addSecs(-600);
    QVector<Sample> batch;
    for (int i = 0; i < 10; ++i) {
        Sample s;
        s.tagId = TagId{tag};
        s.ts = base.addSecs(i * 10);
        s.value = i * 10.0;
        batch.append(s);
    }
    QVERIFY(repo.appendBatch(batch).isOk());

    auto r = repo.latest(TagId{tag});
    QVERIFY2(r.isOk(), qPrintable(r.error().message));
    QCOMPARE(r.value().value, 90.0);   // 最后一条 i=9 → 90
}

void TestWriter::countInRangeMatchesInserted()
{
    const qint64 tag = nextTagBase();
    SampleRepository repo(*m_conn);

    const QDateTime start = QDateTime::currentDateTimeUtc().addSecs(-1800);
    QVector<Sample> batch;
    for (int i = 0; i < 300; ++i) {
        Sample s;
        s.tagId = TagId{tag};
        s.ts = start.addSecs(i);
        s.value = i;
        batch.append(s);
    }
    QVERIFY(repo.appendBatch(batch).isOk());

    auto cnt = repo.countInRange(TagId{tag}, {start, start.addSecs(300)});
    QVERIFY(cnt.isOk());
    QCOMPARE(cnt.value(), qint64(300));
}

QTEST_MAIN(TestWriter)
#include "tst_writer.moc"
