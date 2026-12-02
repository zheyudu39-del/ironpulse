#include "service/acquisition_service.h"

#include "core/logging.h"
#include "protocol/modbus_tcp_driver.h"
#include "service/sample_writer.h"

#include <QThread>
#include <QTimer>
#include <QUrl>

#include <algorithm>

namespace ip {

// 每台设备的运行时：线程 + 驱动 + 轮询定时器 + 专属 SPSC 环
struct AcquisitionService::DeviceRuntime {
    DeviceConfig config;
    QThread *thread = nullptr;
    IProtocolDriver *driver = nullptr;
    QTimer *pollTimer = nullptr;
    ConnState state = ConnState::Disconnected;

    // 每设备一个环：单生产者（该设备的采集线程）单消费者（GUI 聚合器）
    std::unique_ptr<SpscRingBuffer<Sample>> buffer;
};

AcquisitionService::AcquisitionService(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<QVector<ip::Sample>>("QVector<ip::Sample>");
    qRegisterMetaType<ip::ConnState>("ip::ConnState");
    qRegisterMetaType<QVector<ip::SnapshotEntry>>("QVector<ip::SnapshotEntry>");

    m_snapshotTimer = new QTimer(this);
    m_snapshotTimer->setInterval(1000 / m_snapshotHz);
    m_snapshotTimer->setTimerType(Qt::PreciseTimer);
    connect(m_snapshotTimer, &QTimer::timeout, this, &AcquisitionService::emitSnapshot);
}

AcquisitionService::~AcquisitionService()
{
    stop();
    removeAllDevices();
}

Status AcquisitionService::addDevice(const DeviceConfig &config)
{
    auto rt = std::make_unique<DeviceRuntime>();
    rt->config = config;
    // 10Hz × 10 点位 = 100 样本/秒，4096 容量约 40 秒缓冲，足够吸收 UI 卡顿
    rt->buffer = std::make_unique<SpscRingBuffer<Sample>>(4096);

    // ---- 1. 创建采集线程 ----
    rt->thread = new QThread(this);
    rt->thread->setObjectName(QStringLiteral("acq-%1").arg(config.code));

    // ---- 2. 创建驱动并 moveToThread ----
    //
    // 踩过的坑：最初用
    //     connect(thread, &QThread::started, this, lambda)
    // 期望 lambda 在工作线程执行。但 receiver 是 `this`（活在 GUI 线程），
    // AutoConnection 判定为跨线程 → 排队到 GUI 线程。
    // 结果：驱动被创建在 GUI 线程，工作线程里什么都没跑，
    // 而 QModbusTcpClient 的网络 IO 也在 GUI 线程上排队，最终一个样本都没采到。
    //
    // 正确做法（Qt 官方推荐的 moveToThread 模式）：
    //   1. 在创建它的线程里 new 出来
    //   2. moveToThread(workerThread)
    //   3. 用 invokeMethod 在 workerThread 里启动（定时器必须在目标线程创建）
    DeviceRuntime *raw = rt.get();

    const QString scheme = config.url.section(QStringLiteral("://"), 0, 0).toLower();
    std::unique_ptr<IProtocolDriver> driver;
    if (scheme == QLatin1String("modbus-tcp")) {
        driver = std::make_unique<ModbusTcpDriver>();
    } else {
        driver = DriverFactory::create(config.url);
    }

    if (!driver) {
        emit errorOccurred(QStringLiteral("no driver for %1").arg(config.url));
        return makeStatus(ErrorCode::Invalid, QStringLiteral("AcquisitionService::addDevice"),
                          QStringLiteral("未注册的协议：%1").arg(scheme));
    }

    raw->driver = driver.release();

    // ---- 线程模型说明（这是踩了很深坑之后改成的）----
    //
    // Qt 5.15 的 QModbusTcpClient 内部依赖 QTcpSocket + QNetworkAccessManager，
    // 而 QNetworkAccessManager 是**线程绑定的**，且 QModbusTcpClient::connectDevice()
    // 在非主线程会直接卡死（实测：connectDevice() 永不返回，连 error 都不报）。
    //
    // 所以驱动必须留在主线程。真正的并行放在"数据处理"侧：
    //   * Modbus IO：主线程事件循环（网络 IO 本身是非阻塞的，不会卡 UI）
    //   * 样本聚合：主线程 30Hz 定时器（只是一次数组遍历，微秒级）
    //   * 落库：独立写线程（COPY 才是真正的重活）
    //
    // 这不是妥协 —— 网络 IO 和内存聚合本来就不该占满 CPU 核心，
    // 真正需要独立线程的是磁盘写入和未来的历史查询。

    QObject::connect(raw->driver, &IProtocolDriver::samplesReady, this,
                     [this, raw](QVector<Sample> batch) {
                         onDriverSamples(raw, std::move(batch));
                     });

    QObject::connect(raw->driver, &IProtocolDriver::stateChanged, this,
                     [this, raw](ConnState s, const QString &reason) {
                         raw->state = s;
                         emit deviceStateChanged(raw->config.id, s, reason);
                     });

    QObject::connect(raw->driver, &IProtocolDriver::errorOccurred, this,
                     [raw](const QString &msg) {
                         qCWarning(lcAcq) << raw->config.code << msg;
                     });

    // ---- 3. 在 worker 线程里打开连接并启动轮询 ----
    // 注意：QTimer 必须在它要运行的线程里创建，否则 timeout 不会触发。
    Endpoint ep;
    const QUrl url(config.url);
    ep.host = url.host().isEmpty() ? QStringLiteral("127.0.0.1") : url.host();
    ep.port = url.port(502);
    ep.unitId = config.unitId;
    ep.rawUrl = config.url;

    // ---- 在主线程打开连接并启动轮询 ----
    const Status st = raw->driver->open(ep);
    if (!st) {
        qCWarning(lcAcq) << raw->config.code << "open failed:" << st.error().message;
        return makeStatus(st.error().code, QStringLiteral("AcquisitionService::addDevice"),
                          st.error().message);
    }

    raw->pollTimer = new QTimer(raw->driver);
    raw->pollTimer->setInterval(100);   // 10Hz
    QObject::connect(raw->pollTimer, &QTimer::timeout, raw->driver, [raw]() {
        raw->driver->poll(raw->config.tags);
    });
    raw->pollTimer->start();

    qCInfo(lcAcq) << "device" << raw->config.code << "acquisition started";

    // 不再需要 rt->thread —— 保留字段是为了将来把"历史查询"等重活移出去
    m_devices.push_back(std::move(rt));

    qCInfo(lcAcq) << "added device" << config.code << "tags" << config.tags.size();
    return Status::ok();
}

void AcquisitionService::removeAllDevices()
{
    for (auto &rt : m_devices) {
        if (!rt->thread)
            continue;

        // 让驱动在自己的线程里析构：quit 后 thread 的 finished 信号触发 deleteLater
        QObject::connect(rt->thread, &QThread::finished, rt->driver, &QObject::deleteLater);
        rt->thread->quit();
        rt->thread->wait(3000);
        rt->thread->deleteLater();
    }
    m_devices.clear();
}

void AcquisitionService::start()
{
    if (m_running)
        return;
    m_running = true;
    m_snapshotTimer->start();
    qCInfo(lcAcq) << "acquisition started, snapshot" << m_snapshotHz << "Hz";
}

void AcquisitionService::stop()
{
    if (!m_running)
        return;
    m_running = false;
    m_snapshotTimer->stop();
    qCInfo(lcAcq) << "acquisition stopped";
}

void AcquisitionService::setSnapshotHz(int hz)
{
    m_snapshotHz = std::max(1, std::min(120, hz));
    m_snapshotTimer->setInterval(1000 / m_snapshotHz);
}

void AcquisitionService::onDriverSamples(DeviceRuntime *rt, QVector<Sample> batch)
{
    if (!rt || !rt->buffer)
        return;

    // 采集线程 → 该设备专属的无锁环。满了就丢（环内部计数），绝不阻塞。
    for (const Sample &s : batch)
        rt->buffer->push(s);

    m_samplesIn.fetch_add(static_cast<quint64>(batch.size()), std::memory_order_relaxed);

    // 同时送一份给落库线程。
    // enqueue 内部用 mutex + 有界队列，不会阻塞采集线程（满了丢弃并计数）。
    if (m_writer)
        m_writer->enqueue(batch);
}

void AcquisitionService::emitSnapshot()
{
    drainBuffers();

    // 从"最新值表"生成快照。同一 tag 在两次快照之间可能到达多个样本，
    // 只保留最后一个（实时值面板要的是最新值，不是历史）。
    QVector<SnapshotEntry> entries;
    entries.reserve(m_latest.size());
    for (auto it = m_latest.constBegin(); it != m_latest.constEnd(); ++it)
        entries.append(it.value());

    // 注意：即使 entries 为空也要发信号。
    // 否则设备全部掉线后统计停止刷新，界面上的"采样率/累计样本"会冻结在
    // 最后一个值，看起来像程序卡死 —— 这比显示 0 更误导人。
    ++m_snapshotsEmitted;
    emit snapshotReady(entries);
}

void AcquisitionService::drainBuffers()
{
    // 一次最多取 1024 个/设备，避免单帧处理过久阻塞 GUI
    constexpr std::size_t kBatch = 1024;
    Sample scratch[kBatch];

    quint64 dropped = 0;
    int backlog = 0;

    for (auto &rt : m_devices) {
        if (!rt->buffer)
            continue;

        std::size_t n = 0;
        while ((n = rt->buffer->popBatch(scratch, kBatch)) > 0) {
            for (std::size_t i = 0; i < n; ++i) {
                const Sample &s = scratch[i];
                SnapshotEntry e;
                e.tagId = s.tagId;
                e.value = s.value;
                e.quality = s.quality;
                e.ts = s.ts;
                m_latest.insert(s.tagId.value, e);
            }
            if (n < kBatch)
                break;
        }

        dropped += rt->buffer->dropped();
        backlog += static_cast<int>(rt->buffer->size());
    }

    m_totalDropped.store(dropped, std::memory_order_relaxed);
    m_bufferBacklog = backlog;
}

AcquisitionStats AcquisitionService::stats() const
{
    AcquisitionStats s;
    s.samplesIn = m_samplesIn.load(std::memory_order_relaxed);
    s.samplesDropped = m_totalDropped.load(std::memory_order_relaxed);
    s.snapshotsEmitted = m_snapshotsEmitted;
    s.bufferBacklog = m_bufferBacklog;
    return s;
}

QVector<ConnState> AcquisitionService::deviceStates() const
{
    QVector<ConnState> out;
    out.reserve(static_cast<int>(m_devices.size()));
    for (const auto &rt : m_devices)
        out.append(rt->state);
    return out;
}

} // namespace ip
