// tst_workorder —— W7：SKIP LOCKED 抢单、状态机、乐观锁、LISTEN/NOTIFY
//
// 这组测试验证的是 UI 完全测不出来的东西：
//   * 多线程并发抢单：不重复、不阻塞、不丢单
//   * 状态机拒绝非法转移
//   * 乐观锁：过期版本号的更新影响 0 行
//   * LISTEN/NOTIFY 真的能收到跨连接的通知
//
// 为什么必须并发测：
//   "抢单"这个功能在单人点按钮时永远是好的。只有在两个运维
//   同一毫秒点"领取"时才会暴露 —— 那正是 SKIP LOCKED 存在的理由。

#include "core/dbconfig.h"
#include "core/logging.h"
#include "data/migration_runner.h"
#include "data/pg_connection.h"
#include "data/pg_pool.h"
#include "data/pg_result.h"
#include "data/resources.h"
#include "service/pg_notifier.h"
#include "service/work_order_service.h"

#include <QSet>
#include <QSignalSpy>
#include <QtTest>

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

using namespace ip;

class TestWorkOrder : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void init();

    // SKIP LOCKED
    void claimReturnsDistinctOrders();
    void concurrentClaimHasNoDuplicates();
    void claimFailsWhenEmpty();

    // 状态机
    void illegalTransitionRejected();
    void legalTransitionSucceeds();

    // 乐观锁
    void staleVersionUpdateAffectsNoRows();

    // NOTIFY
    void notifyReceivedAcrossConnections();

private:
    void seedOrders(int count);

    DbConfig m_cfg;
    PgPool *m_pool = nullptr;
};

void TestWorkOrder::initTestCase()
{
    ip_init_data_resources();
    m_cfg = DbConfig::load();
    if (m_cfg.password.isEmpty())
        QSKIP("IP_DB_PASSWORD 未设置");

    m_pool = new PgPool();
    // 12 条连接：并发抢单测试有 4 个线程，每个 claimNext() 在提交后
    // 仍持有自己的租约去调 reloadCounts()（再借一条），瞬时占用 8 条；
    // 主线程还要留一条做断言查询。留足余量避免测试本身被池饿死。
    const Status st = m_pool->init(m_cfg.conninfo(), 12);
    if (!st)
        QSKIP(qPrintable(st.error().message));

    auto leaseResult = m_pool->acquire();
    auto lease = leaseResult.take();
    auto applied = MigrationRunner::apply(*lease, MigrationRunner::loadEmbedded());
    QVERIFY2(applied.isOk(), qPrintable(applied.error().message));
}

void TestWorkOrder::cleanupTestCase()
{
    if (m_pool) {
        m_pool->shutdown();
        delete m_pool;
        m_pool = nullptr;
    }
}

void TestWorkOrder::init()
{
    auto leaseResult = m_pool->acquire();
    auto lease = leaseResult.take();
    lease->exec(QStringLiteral("DELETE FROM app.work_order"));
}

void TestWorkOrder::seedOrders(int count)
{
    auto leaseResult = m_pool->acquire();
    auto lease = leaseResult.take();
    for (int i = 0; i < count; ++i) {
        lease->exec(QStringLiteral(
            "INSERT INTO app.work_order (code, title, state, version) "
            "VALUES ($1, $2, 1, 0)"),
            {QStringLiteral("TEST-%1").arg(i), QStringLiteral("测试工单 %1").arg(i)});
    }
}

// ---- SKIP LOCKED ------------------------------------------------------------

void TestWorkOrder::claimReturnsDistinctOrders()
{
    seedOrders(4);

    WorkOrderService a;
    WorkOrderService b;
    a.setPool(m_pool);
    b.setPool(m_pool);
    a.setCurrentUser(QStringLiteral("alice"));
    b.setCurrentUser(QStringLiteral("bob"));

    // 两个人各抢两次，必须拿到 4 个不同的工单
    QSet<qint64> claimed;
    for (int i = 0; i < 2; ++i) {
        const qint64 idA = a.claimNext();
        QVERIFY2(idA > 0, "alice 应当能领到工单");
        QVERIFY2(!claimed.contains(idA), "工单被重复领取");
        claimed.insert(idA);

        const qint64 idB = b.claimNext();
        QVERIFY2(idB > 0, "bob 应当能领到工单");
        QVERIFY2(!claimed.contains(idB), "工单被重复领取");
        claimed.insert(idB);
    }

    QCOMPARE(claimed.size(), 4);

    // 数据库里 4 个工单应当都有归属，且各 2 个
    auto leaseResult = m_pool->acquire();
    auto lease = leaseResult.take();
    auto r = lease->exec(QStringLiteral(
        "SELECT assignee, count(*) FROM app.work_order GROUP BY assignee ORDER BY assignee"));
    QVERIFY(r.isOk());
    QCOMPARE(r.value().rowCount(), 2);
    QCOMPARE(r.value().text(0, 0), QStringLiteral("alice"));
    QCOMPARE(r.value().toInt(0, 1), 2);
    QCOMPARE(r.value().text(1, 0), QStringLiteral("bob"));
    QCOMPARE(r.value().toInt(1, 1), 2);
}

void TestWorkOrder::concurrentClaimHasNoDuplicates()
{
    // 真正的并发：4 个线程同时抢 40 个工单。
    // 每个线程循环 claimNext() 直到返回 -1（没有可领的了）。
    //
    // 如果实现用了朴素的 "SELECT ... WHERE assignee IS NULL" + UPDATE，
    // 这里就会出现同一个 id 被两个线程都领到 —— 测试会立刻失败。
    constexpr int kOrders = 40;
    constexpr int kThreads = 4;
    seedOrders(kOrders);

    std::mutex mu;
    std::vector<qint64> claimedIds;
    std::atomic<int> threadFailures{0};

    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([this, t, &mu, &claimedIds, &threadFailures]() {
            WorkOrderService svc;
            svc.setPool(m_pool);
            svc.setCurrentUser(QStringLiteral("worker-%1").arg(t));

            std::vector<qint64> local;
            qint64 id = 0;
            while ((id = svc.claimNext()) > 0)
                local.push_back(id);

            // 最后必须是因为"领完了"而退出，不能是因为错误
            if (id != -1)
                threadFailures.fetch_add(1);

            std::lock_guard<std::mutex> lock(mu);
            claimedIds.insert(claimedIds.end(), local.begin(), local.end());
        });
    }
    for (auto &w : workers)
        w.join();

    QCOMPARE(threadFailures.load(), 0);
    QCOMPARE(static_cast<int>(claimedIds.size()), kOrders);

    // 无重复
    const QSet<qint64> unique(claimedIds.begin(), claimedIds.end());
    QCOMPARE(unique.size(), kOrders);

    // 库里 40 条都已被领取，且没有一条被领两次
    auto leaseResult = m_pool->acquire();
    auto lease = leaseResult.take();
    auto r = lease->exec(QStringLiteral(
        "SELECT count(*), count(DISTINCT id) FROM app.work_order "
        "WHERE assignee IS NOT NULL AND state = 2"));
    QVERIFY(r.isOk());
    QCOMPARE(r.value().toInt(0, 0), kOrders);
    QCOMPARE(r.value().toInt(0, 1), kOrders);
}

void TestWorkOrder::claimFailsWhenEmpty()
{
    WorkOrderService svc;
    svc.setPool(m_pool);
    svc.setCurrentUser(QStringLiteral("alice"));

    // 表是空的（init 清过了）
    QCOMPARE(svc.claimNext(), qint64(-1));
}

// ---- 状态机 -----------------------------------------------------------------

void TestWorkOrder::illegalTransitionRejected()
{
    seedOrders(1);

    auto leaseResult = m_pool->acquire();
    auto lease = leaseResult.take();
    auto idResult = lease->exec(QStringLiteral("SELECT id FROM app.work_order LIMIT 1"));
    const qint64 id = idResult.value().toLongLong(0, 0);

    WorkOrderService svc;
    svc.setPool(m_pool);

    // released(1) → done(3) 是非法转移（必须先 in_progress）
    QSignalSpy failSpy(&svc, &WorkOrderService::transitionFailed);
    QVERIFY2(!svc.transition(id, 3), "released 不能直接跳到 done");
    QCOMPARE(failSpy.count(), 1);

    // 状态没变
    auto r = lease->exec(QStringLiteral("SELECT state FROM app.work_order WHERE id = $1"), {id});
    QCOMPARE(r.value().toInt(0, 0), 1);
}

void TestWorkOrder::legalTransitionSucceeds()
{
    seedOrders(1);

    auto leaseResult = m_pool->acquire();
    auto lease = leaseResult.take();
    auto idResult = lease->exec(QStringLiteral("SELECT id FROM app.work_order LIMIT 1"));
    const qint64 id = idResult.value().toLongLong(0, 0);

    WorkOrderService svc;
    svc.setPool(m_pool);

    // released(1) → in_progress(2) → done(3) → closed(4)
    QVERIFY(svc.transition(id, 2));
    QVERIFY(svc.transition(id, 3));
    QVERIFY(svc.transition(id, 4));

    auto r = lease->exec(QStringLiteral("SELECT state, version FROM app.work_order WHERE id = $1"),
                         {id});
    QCOMPARE(r.value().toInt(0, 0), 4);
    QCOMPARE(r.value().toInt(0, 1), 3);   // 三次转移，版本 +3
}

// ---- 乐观锁 -----------------------------------------------------------------

void TestWorkOrder::staleVersionUpdateAffectsNoRows()
{
    // transition() 的写语句是 UPDATE ... WHERE id = $1 AND version = $2。
    // 这里直接验证这条 SQL 的语义：版本对不上时影响 0 行 ——
    // 调用方据此判断"工单已被他人修改"，而不是静默覆盖别人的修改。
    seedOrders(1);

    auto leaseResult = m_pool->acquire();
    auto lease = leaseResult.take();
    auto idResult = lease->exec(QStringLiteral("SELECT id FROM app.work_order LIMIT 1"));
    const qint64 id = idResult.value().toLongLong(0, 0);

    auto cur = lease->exec(QStringLiteral("SELECT version FROM app.work_order WHERE id = $1"), {id});
    const int staleVersion = cur.value().toInt(0, 0);

    // 模拟"别人抢先改了一次"，版本 +1
    lease->exec(QStringLiteral(
        "UPDATE app.work_order SET version = version + 1 WHERE id = $1"), {id});

    // 我手里的旧版本号已经过期，更新必须落空
    auto upd = lease->exec(QStringLiteral(
        "UPDATE app.work_order SET state = 4 WHERE id = $1 AND version = $2"),
        {id, staleVersion});
    QVERIFY(upd.isOk());
    QCOMPARE(upd.value().affectedRows(), qint64(0));

    // 用当前版本号则能成功（证明失败原因确实是版本，而不是别的）
    auto fresh = lease->exec(QStringLiteral("SELECT version FROM app.work_order WHERE id = $1"), {id});
    auto ok = lease->exec(QStringLiteral(
        "UPDATE app.work_order SET state = 2 WHERE id = $1 AND version = $2"),
        {id, fresh.value().toInt(0, 0)});
    QVERIFY(ok.isOk());
    QCOMPARE(ok.value().affectedRows(), qint64(1));
}

// ---- NOTIFY -----------------------------------------------------------------

void TestWorkOrder::notifyReceivedAcrossConnections()
{
    // 监听方：独占一条连接，不进池
    PgNotifier notifier;
    QVERIFY2(notifier.start(m_cfg.conninfo(), {QStringLiteral("work_order_changed")}),
             "无法建立监听连接");

    QSignalSpy notifySpy(&notifier, &PgNotifier::notificationReceived);

    // 写入方：走连接池的另一条连接
    auto leaseResult = m_pool->acquire();
    auto lease = leaseResult.take();
    auto ins = lease->exec(QStringLiteral(
        "INSERT INTO app.work_order (code, title, state, version) "
        "VALUES ('NOTIFY-TEST', '通知测试', 1, 0) RETURNING id"));
    QVERIFY(ins.isOk());
    const qint64 newId = ins.value().toLongLong(0, 0);

    // NOTIFY 在事务提交后才发。这里 autocommit，所以立即发出。
    // 轮询间隔 200ms，给 2 秒余量。
    QTRY_VERIFY_WITH_TIMEOUT(notifySpy.count() > 0, 2000);

    bool found = false;
    for (const auto &args : notifySpy) {
        if (args.at(0).toString() == QLatin1String("work_order_changed")
            && args.at(1).toString() == QString::number(newId)) {
            found = true;
            break;
        }
    }
    QVERIFY2(found, "应当收到包含新工单 id 的通知");

    notifier.stop();
}

QTEST_MAIN(TestWorkOrder)
#include "tst_workorder.moc"
