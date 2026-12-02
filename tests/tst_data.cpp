// tst_data —— 集成测试，需要真实 PostgreSQL
//
// 设计：未配置密码时自动 QSKIP，不会误报失败（CI 里可以无条件跑）。
// 本地跑：set IP_DB_PASSWORD=xxx && tst_data.exe
//
// 每个用例用独立的 schema 前缀避免互相污染 —— 这里用独立的测试库更简单，
// 但为了避免测试破坏开发数据，W1 阶段只做只读验证 + 临时表。

#include "core/dbconfig.h"
#include "data/migration_runner.h"
#include "data/pg_connection.h"
#include "data/pg_pool.h"
#include "data/pg_result.h"
#include "data/resources.h"

#include <QtTest>

using namespace ip;

class TestData : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void connectAndPing();
    void parameterizedQuery();
    void transactionRollbackOnDestruct();
    void transactionCommit();
    void migrationIsIdempotent();
    void schemaVersionReadable();
    void poolLeaseAndReturn();
    void poolThreadAffinityIsDocumented();

private:
    DbConfig m_cfg;
    bool m_available = false;
};

void TestData::initTestCase()
{
    ip_init_data_resources();
    m_cfg = DbConfig::load();
    if (m_cfg.password.isEmpty())
        QSKIP("IP_DB_PASSWORD 未设置，跳过集成测试");

    PgConnection probe;
    const Status st = probe.open(m_cfg.conninfo());
    if (!st) {
        QSKIP(qPrintable(QStringLiteral("无法连接数据库：%1").arg(st.error().message)));
    }
    m_available = true;
}

void TestData::connectAndPing()
{
    PgConnection conn;
    const Status st = conn.open(m_cfg.conninfo());
    QVERIFY2(st.isOk(), qPrintable(st.error().message));
    QVERIFY(conn.isOpen());
    QVERIFY(conn.ping());
    QVERIFY(!conn.backendPid().isEmpty());
}

void TestData::parameterizedQuery()
{
    PgConnection conn;
    QVERIFY(conn.open(m_cfg.conninfo()).isOk());

    // 参数化查询：中文、null、特殊字符都应正确往返
    const QString payload = QStringLiteral("温度 'quoted' \\ 测试");
    auto r = conn.exec(QStringLiteral("SELECT $1::text AS v, $2::int AS n, $3::text AS z"),
                       {payload, 42, QVariant()});
    QVERIFY2(r.isOk(), qPrintable(r.error().message));

    const auto &res = r.value();
    QCOMPARE(res.rowCount(), 1);
    QCOMPARE(res.text(0, 0), payload);
    QCOMPARE(res.toInt(0, 1), 42);
    QVERIFY(res.isNull(0, 2));
}

void TestData::transactionRollbackOnDestruct()
{
    PgConnection conn;
    QVERIFY(conn.open(m_cfg.conninfo()).isOk());

    // 建一张临时表，只在本会话可见
    QVERIFY(conn.exec(QStringLiteral(
        "CREATE TEMP TABLE tx_probe(id int) ON COMMIT PRESERVE ROWS")).isOk());
    QVERIFY(conn.exec(QStringLiteral("DELETE FROM tx_probe")).isOk());

    {
        PgConnection::Transaction tx(conn);
        QVERIFY(tx.begin().isOk());
        QVERIFY(conn.exec(QStringLiteral("INSERT INTO tx_probe VALUES (1)")).isOk());
        // 故意不 commit —— 析构应自动回滚
    }

    auto after = conn.exec(QStringLiteral("SELECT count(*) FROM tx_probe"));
    QVERIFY(after.isOk());
    QCOMPARE(after.value().toInt(0, 0), 0);
}

void TestData::transactionCommit()
{
    PgConnection conn;
    QVERIFY(conn.open(m_cfg.conninfo()).isOk());
    QVERIFY(conn.exec(QStringLiteral(
        "CREATE TEMP TABLE tx_probe2(id int) ON COMMIT PRESERVE ROWS")).isOk());
    QVERIFY(conn.exec(QStringLiteral("DELETE FROM tx_probe2")).isOk());

    {
        PgConnection::Transaction tx(conn);
        QVERIFY(tx.begin().isOk());
        QVERIFY(conn.exec(QStringLiteral("INSERT INTO tx_probe2 VALUES (7)")).isOk());
        QVERIFY(tx.commit().isOk());
    }

    auto after = conn.exec(QStringLiteral("SELECT count(*) FROM tx_probe2"));
    QVERIFY(after.isOk());
    QCOMPARE(after.value().toInt(0, 0), 1);
}

void TestData::migrationIsIdempotent()
{
    PgConnection conn;
    QVERIFY(conn.open(m_cfg.conninfo()).isOk());

    const auto migrations = MigrationRunner::loadEmbedded();
    QVERIFY(!migrations.isEmpty());

    // 第一次可能应用，第二次必须是 0
    auto first = MigrationRunner::apply(conn, migrations);
    QVERIFY2(first.isOk(), qPrintable(first.error().message));

    auto second = MigrationRunner::apply(conn, migrations);
    QVERIFY2(second.isOk(), qPrintable(second.error().message));
    QCOMPARE(second.value(), 0);
}

void TestData::schemaVersionReadable()
{
    PgConnection conn;
    QVERIFY(conn.open(m_cfg.conninfo()).isOk());

    auto v = MigrationRunner::currentVersion(conn);
    QVERIFY2(v.isOk(), qPrintable(v.error().message));
    QVERIFY(v.value() >= 1);
}

void TestData::poolLeaseAndReturn()
{
    PgPool pool;
    const Status st = pool.init(m_cfg.conninfo(), 2);
    QVERIFY2(st.isOk(), qPrintable(st.error().message));
    QCOMPARE(pool.capacity(), 2);
    QCOMPARE(pool.available(), 2);

    {
        auto lease = pool.acquire();
        QVERIFY2(lease.isOk(), qPrintable(lease.error().message));
        QCOMPARE(pool.available(), 1);
        QVERIFY(lease.value()->ping());
    }
    // 租约析构后连接应回到池里
    QCOMPARE(pool.available(), 2);

    pool.shutdown();
    QVERIFY(!pool.isInitialized());
}

void TestData::poolThreadAffinityIsDocumented()
{
    // 这条测试说明"不能做什么"：把一条连接借给线程 A，再在线程 B 用，
    // debug 构建下会命中 Q_ASSERT。
    // 正常构建（NDEBUG）下不 assert，所以这里只验证"同线程用没问题"。
    PgPool pool;
    QVERIFY(pool.init(m_cfg.conninfo(), 1).isOk());

    auto lease = pool.acquire();
    QVERIFY(lease.isOk());
    QVERIFY(lease.value()->ping());     // 同线程，OK

    // 正确做法：跨线程时各自 acquire 自己的连接，而不是共享
    pool.shutdown();
}

QTEST_MAIN(TestData)
#include "tst_data.moc"
