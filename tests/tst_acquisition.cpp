// tst_acquisition —— W2 的单元测试（不依赖真实网络）
//
// 覆盖：
//   * SPSC 环形缓冲：顺序、批量、满载丢弃、丢弃计数
//   * DriverFactory：按 scheme 创建、未知 scheme 返回空
//   * DeviceSimulator：信号发生器在量程内、故障注入生效
//   * AcquisitionService：模拟器 → 驱动 → 环形缓冲 → 快照 的端到端链路
//
// 最后一组会真的起一个 Modbus TCP 服务器（127.0.0.1 上的随机高位端口），
// 所以它同时是集成测试。端口冲突时跳过。

#include "core/ring_buffer.h"
#include "protocol/modbus_tcp_driver.h"
#include "protocol/protocol_driver.h"
#include "service/acquisition_service.h"
#include "simulator/device_simulator.h"

#include <QSignalSpy>
#include <QtTest>

using namespace ip;

class TestAcquisition : public QObject
{
    Q_OBJECT

private slots:
    // ---- 环形缓冲 ------------------------------------------------------------
    void ringBufferFifo();
    void ringBufferBatch();
    void ringBufferDropWhenFull();
    void ringBufferDroppedCounter();

    // ---- 驱动工厂 ------------------------------------------------------------
    void factoryUnknownScheme();
    void factoryModbusTcp();

    // ---- 模拟器 --------------------------------------------------------------
    void simulatorValuesInRange();
    void simulatorOverheatInjection();
    void simulatorDiscreteTag();

    // ---- 端到端 --------------------------------------------------------------
    void endToEndSnapshot();
};

// =============================================================================
// 环形缓冲
// =============================================================================

void TestAcquisition::ringBufferFifo()
{
    SpscRingBuffer<int> rb(8);
    QCOMPARE(rb.capacity(), std::size_t(8));

    for (int i = 0; i < 5; ++i)
        QVERIFY(rb.push(i));
    QCOMPARE(rb.size(), std::size_t(5));

    int out[8] = {};
    QCOMPARE(rb.popBatch(out, 8), std::size_t(5));
    for (int i = 0; i < 5; ++i)
        QCOMPARE(out[i], i);
    QVERIFY(rb.empty());
}

void TestAcquisition::ringBufferBatch()
{
    SpscRingBuffer<int> rb(16);
    for (int i = 0; i < 10; ++i)
        rb.push(i);

    int out[16] = {};
    // 只取 4 个：验证批量上限生效，剩余 6 个仍在环里
    QCOMPARE(rb.popBatch(out, 4), std::size_t(4));
    QCOMPARE(out[3], 3);
    QCOMPARE(rb.size(), std::size_t(6));

    QCOMPARE(rb.popBatch(out, 16), std::size_t(6));
    QCOMPARE(out[0], 4);    // 接着上次的位置继续
    QCOMPARE(out[5], 9);
}

void TestAcquisition::ringBufferDropWhenFull()
{
    SpscRingBuffer<int> rb(4);
    QVERIFY(rb.push(1));
    QVERIFY(rb.push(2));
    QVERIFY(rb.push(3));
    QVERIFY(rb.push(4));

    // 满了：第 5 个必须被拒绝，而不是覆盖或阻塞
    QVERIFY(!rb.push(5));
    QCOMPARE(rb.size(), std::size_t(4));

    int out[4] = {};
    QCOMPARE(rb.popBatch(out, 4), std::size_t(4));
    QCOMPARE(out[0], 1);    // 最旧的仍在，新数据被丢弃
    QCOMPARE(out[3], 4);
}

void TestAcquisition::ringBufferDroppedCounter()
{
    SpscRingBuffer<int> rb(2);
    rb.push(1);
    rb.push(2);
    QVERIFY(!rb.push(3));
    QVERIFY(!rb.push(4));

    QCOMPARE(rb.dropped(), std::uint64_t(2));
    rb.resetDropped();
    QCOMPARE(rb.dropped(), std::uint64_t(0));
}

// =============================================================================
// 驱动工厂
// =============================================================================

void TestAcquisition::factoryUnknownScheme()
{
    QVERIFY(DriverFactory::create(QStringLiteral("bogus://x")).get() == nullptr);
    QVERIFY(DriverFactory::create(QStringLiteral("no-scheme")).get() == nullptr);
}

void TestAcquisition::factoryModbusTcp()
{
    DriverFactory::registerDriver(QStringLiteral("modbus-tcp"), [] {
        return std::unique_ptr<IProtocolDriver>(new ModbusTcpDriver());
    });

    auto drv = DriverFactory::create(QStringLiteral("modbus-tcp://127.0.0.1:5020"));
    QVERIFY(drv != nullptr);
    QCOMPARE(drv->name(), QStringLiteral("modbus-tcp"));
    QVERIFY(DriverFactory::supportedSchemes().contains(QStringLiteral("modbus-tcp")));
}

// =============================================================================
// 模拟器
// =============================================================================

void TestAcquisition::simulatorValuesInRange()
{
    DeviceSimulator sim;
    const auto tags = DeviceSimulator::defaultTags();
    QCOMPARE(tags.size(), 10);

    // 直接调 tick()，不启动网络
    for (int i = 0; i < 100; ++i)
        sim.tick();

    for (int i = 0; i < tags.size(); ++i) {
        const double v = sim.currentValue(i);
        const auto &spec = tags.at(i);
        // 允许一定超调（噪声），但不能是荒谬值
        QVERIFY2(v >= spec.rangeLow - 20.0 && v <= spec.rangeHigh + 20.0,
                 qPrintable(QStringLiteral("%1 = %2 超出量程 [%3, %4]")
                                .arg(spec.code).arg(v)
                                .arg(spec.rangeLow).arg(spec.rangeHigh)));
    }
}

void TestAcquisition::simulatorOverheatInjection()
{
    DeviceSimulator sim;
    const auto tags = DeviceSimulator::defaultTags();

    // temp 是第 0 个点位
    QCOMPARE(tags.at(0).code, QStringLiteral("temp"));
    const double before = sim.currentValue(0);

    sim.injectOverheat(130.0, 60);

    // 过热是 20 秒线性爬升；跑 25 秒应当到达目标附近
    for (int i = 0; i < 250; ++i)
        sim.tick();

    const double after = sim.currentValue(0);
    QVERIFY2(after > before, "过热注入后温度应当上升");
    QVERIFY2(after > 120.0,
             qPrintable(QStringLiteral("温度应当越过 120 阈值，实际 %1").arg(after)));
}

void TestAcquisition::simulatorDiscreteTag()
{
    DeviceSimulator sim;
    const auto tags = DeviceSimulator::defaultTags();

    // run 是第 9 个点位，离散量
    QVERIFY(tags.at(9).discrete);

    for (int i = 0; i < 50; ++i) {
        sim.tick();
        const double v = sim.currentValue(9);
        QVERIFY2(v == 0.0 || v == 1.0,
                 qPrintable(QStringLiteral("离散量只能是 0/1，实际 %1").arg(v)));
    }
}

// =============================================================================
// 端到端：模拟器 → Modbus TCP → 驱动 → 环形缓冲 → 快照
// =============================================================================

void TestAcquisition::endToEndSnapshot()
{
    // 用高位端口降低冲突概率
    const quint16 port = static_cast<quint16>(35020 + (QCoreApplication::applicationPid() % 500));

    DeviceSimulator sim;
    sim.setUnitId(1);
    if (!sim.start(QStringLiteral("127.0.0.1"), port))
        QSKIP(qPrintable(QStringLiteral("无法监听端口 %1：%2").arg(port).arg(sim.errorString())));

    AcquisitionService acq;

    DeviceConfig cfg;
    cfg.id = DeviceId{1};
    cfg.code = QStringLiteral("SIM-T");
    cfg.name = QStringLiteral("测试设备");
    cfg.url = QStringLiteral("modbus-tcp://127.0.0.1:%1").arg(port);
    cfg.unitId = 1;
    for (int a = 0; a < 10; ++a) {
        TagAddress tag;
        tag.tagId = TagId{a + 1};
        tag.registerAddr = static_cast<quint16>(a);
        tag.scale = 1.0;
        tag.rangeLow = 0.0;
        tag.rangeHigh = 65535.0;    // 放宽，避免质量码干扰断言
        cfg.tags.append(tag);
    }

    QVERIFY(acq.addDevice(cfg).isOk());

    QSignalSpy snapSpy(&acq, &AcquisitionService::snapshotReady);
    acq.start();

    // 等快照：10Hz 轮询 + 30Hz 聚合，2 秒足够
    QVERIFY2(snapSpy.wait(4000), "4 秒内未收到任何快照");

    // 再收几帧，确认是持续输出而不是偶然一次
    QTRY_VERIFY_WITH_TIMEOUT(snapSpy.count() >= 5, 4000);

    const auto entries = snapSpy.last().at(0).value<QVector<SnapshotEntry>>();
    QCOMPARE(entries.size(), 10);       // 10 个点位都有值

    const auto stats = acq.stats();
    QVERIFY2(stats.samplesIn > 0, "应当收到样本");
    QVERIFY2(stats.snapshotsEmitted >= 5, "应当发出多帧快照");
    QCOMPARE(stats.samplesDropped, quint64(0));   // 消费得过来就不该丢

    acq.stop();
    acq.removeAllDevices();
    sim.stop();
}

QTEST_MAIN(TestAcquisition)
#include "tst_acquisition.moc"
