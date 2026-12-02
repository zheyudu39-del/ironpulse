// tst_dashboard —— W4：看板布局的持久化与乐观锁
//
// 这组测试比"点按钮截图"更有价值：它验证的是并发正确性，
// 而这正是 UI 自动化测不出来的部分。
//
// 覆盖：
//   * 默认布局的构建
//   * 网格坐标的吸附与边界钳制
//   * JSONB 往返（toJson / fromJson）
//   * 保存后 version 自增
//   * 两个会话并发保存 → 后保存的收到冲突

#include "core/dbconfig.h"
#include "core/logging.h"
#include "data/migration_runner.h"
#include "data/pg_connection.h"
#include "data/pg_pool.h"
#include "data/pg_result.h"
#include "data/resources.h"
#include "viewmodel/dashboard_model.h"

#include <QtTest>

using namespace ip;

class TestDashboard : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    // 纯逻辑（不需要数据库）
    void defaultLayoutHasWidgets();
    void moveWidgetSnapsToGrid();
    void moveWidgetClampsToBounds();
    void addAndRemoveWidget();

    // 需要数据库
    void saveIncrementsVersion();
    void concurrentSaveConflicts();
    void loadRestoresLayout();

private:
    DbConfig m_cfg;
    PgPool *m_pool = nullptr;
    int m_testDashboardId = 9901;
};

void TestDashboard::initTestCase()
{
    ip_init_data_resources();
    m_cfg = DbConfig::load();
    if (m_cfg.password.isEmpty())
        QSKIP("IP_DB_PASSWORD 未设置");

    m_pool = new PgPool();
    const Status st = m_pool->init(m_cfg.conninfo(), 2);
    if (!st)
        QSKIP(qPrintable(st.error().message));

    auto leaseResult = m_pool->acquire();
    if (!leaseResult)
        QSKIP("无法借出连接");
    auto lease = leaseResult.take();

    const auto migrations = MigrationRunner::loadEmbedded();
    auto applied = MigrationRunner::apply(*lease, migrations);
    QVERIFY2(applied.isOk(), qPrintable(applied.error().message));

    // 清理上次残留
    lease->exec(QStringLiteral("DELETE FROM app.dashboard WHERE id = $1"), {m_testDashboardId});
}

void TestDashboard::cleanupTestCase()
{
    if (m_pool) {
        auto leaseResult = m_pool->acquire();
        if (leaseResult) {
            auto lease = leaseResult.take();
            lease->exec(QStringLiteral("DELETE FROM app.dashboard WHERE id = $1"),
                        {m_testDashboardId});
        }
        m_pool->shutdown();
        delete m_pool;
        m_pool = nullptr;
    }
}

void TestDashboard::defaultLayoutHasWidgets()
{
    DashboardModel m;
    QVERIFY(m.count() >= 6);
    QCOMPARE(m.columns(), 12);
    QVERIFY(!m.dirty());
}

void TestDashboard::moveWidgetSnapsToGrid()
{
    DashboardModel m;
    m.moveWidget(0, 5, 2, 4, 1);

    const QModelIndex idx = m.index(0, 0);
    QCOMPARE(m.data(idx, DashboardModel::ColRole).toInt(), 5);
    QCOMPARE(m.data(idx, DashboardModel::RowRole).toInt(), 2);
    QVERIFY(m.dirty());
}

void TestDashboard::moveWidgetClampsToBounds()
{
    DashboardModel m;

    // 列超出右边界：应当被钳到 columns - colSpan = 12 - 4 = 8
    m.moveWidget(0, 999, 0, 4, 1);
    QCOMPARE(m.data(m.index(0, 0), DashboardModel::ColRole).toInt(), 8);

    // 负坐标应当被钳到 0
    m.moveWidget(0, -5, -3, 4, 1);
    QCOMPARE(m.data(m.index(0, 0), DashboardModel::ColRole).toInt(), 0);
    QCOMPARE(m.data(m.index(0, 0), DashboardModel::RowRole).toInt(), 0);

    // span 超过列数应当被钳到 columns
    m.moveWidget(0, 0, 0, 99, 1);
    QCOMPARE(m.data(m.index(0, 0), DashboardModel::ColSpanRole).toInt(), 12);
}

void TestDashboard::addAndRemoveWidget()
{
    DashboardModel m;
    const int before = m.count();

    m.addWidget(42, QStringLiteral("测试卡片"), DashboardModel::Trend);
    QCOMPARE(m.count(), before + 1);

    m.removeWidget(m.count() - 1);
    QCOMPARE(m.count(), before);
}

void TestDashboard::saveIncrementsVersion()
{
    auto leaseResult = m_pool->acquire();
    QVERIFY(leaseResult.isOk());
    auto lease = leaseResult.take();
    lease->exec(QStringLiteral("DELETE FROM app.dashboard WHERE id = $1"),
                {m_testDashboardId});

    DashboardModel m;
    m.setPool(m_pool);

    // 第一次保存：INSERT，version = 1
    // 注意 DashboardModel::save 用的是 m_dashboardId（默认 1），
    // 这里通过 load 一个不存在的 id 来切换目标
    QVERIFY(m.load(m_testDashboardId));   // 不存在 → 用默认布局
    QVERIFY(m.save());
    QVERIFY(!m.dirty());

    auto r = lease->exec(
        QStringLiteral("SELECT version FROM app.dashboard WHERE id = $1"),
        {m_testDashboardId});
    QVERIFY(r.isOk());
    QCOMPARE(r.value().toInt(0, 0), 1);

    // 第二次保存：UPDATE，version = 2
    m.moveWidget(0, 6, 3, 4, 1);
    QVERIFY(m.save());

    r = lease->exec(
        QStringLiteral("SELECT version FROM app.dashboard WHERE id = $1"),
        {m_testDashboardId});
    QCOMPARE(r.value().toInt(0, 0), 2);
}

void TestDashboard::concurrentSaveConflicts()
{
    auto leaseResult = m_pool->acquire();
    QVERIFY(leaseResult.isOk());
    auto lease = leaseResult.take();
    lease->exec(QStringLiteral("DELETE FROM app.dashboard WHERE id = $1"),
                {m_testDashboardId});

    // 先由 A 建立初始记录并保存一次 → version = 1
    {
        DashboardModel seed;
        seed.setPool(m_pool);
        QVERIFY(seed.load(m_testDashboardId));
        QVERIFY(seed.save());
    }

    // 会话 A 与 B 都加载同一版本（version = 1）
    DashboardModel a;
    DashboardModel b;
    a.setPool(m_pool);
    b.setPool(m_pool);
    QVERIFY(a.load(m_testDashboardId));
    QVERIFY(b.load(m_testDashboardId));

    // A 先保存成功，version 变成 2
    a.moveWidget(0, 2, 1, 4, 1);
    QVERIFY(a.save());

    // B 还持有旧版本（1），保存应当失败
    b.moveWidget(0, 8, 4, 4, 1);
    QSignalSpy failSpy(&b, &DashboardModel::saveFailed);
    QVERIFY2(!b.save(), "过期的 version 应当保存失败");
    QCOMPARE(failSpy.count(), 1);
    QVERIFY(failSpy.first().at(0).toString().contains(QStringLiteral("修改")));

    // 数据库里的版本仍是 2（B 的写入没有生效）
    auto r = lease->exec(
        QStringLiteral("SELECT version FROM app.dashboard WHERE id = $1"),
        {m_testDashboardId});
    QCOMPARE(r.value().toInt(0, 0), 2);
}

void TestDashboard::loadRestoresLayout()
{
    auto leaseResult = m_pool->acquire();
    QVERIFY(leaseResult.isOk());
    auto lease = leaseResult.take();
    lease->exec(QStringLiteral("DELETE FROM app.dashboard WHERE id = $1"),
                {m_testDashboardId});

    DashboardModel saver;
    saver.setPool(m_pool);
    QVERIFY(saver.load(m_testDashboardId));
    saver.moveWidget(0, 7, 5, 4, 1);
    const int expectedCol = saver.data(saver.index(0, 0), DashboardModel::ColRole).toInt();
    const int expectedRow = saver.data(saver.index(0, 0), DashboardModel::RowRole).toInt();
    QVERIFY(saver.save());

    // 新实例从数据库加载，应当还原坐标
    DashboardModel loader;
    loader.setPool(m_pool);
    QVERIFY(loader.load(m_testDashboardId));
    QCOMPARE(loader.data(loader.index(0, 0), DashboardModel::ColRole).toInt(), expectedCol);
    QCOMPARE(loader.data(loader.index(0, 0), DashboardModel::RowRole).toInt(), expectedRow);
    QVERIFY(!loader.dirty());
}

QTEST_MAIN(TestDashboard)
#include "tst_dashboard.moc"
