#include "simulator/device_simulator.h"

#include "core/logging.h"

#include <QModbusDataUnit>
#include <QModbusTcpServer>
#include <QRandomGenerator>
#include <QTimer>

#include <cmath>

// MSVC 的 <cmath> 默认不定义 M_PI（它是 POSIX 扩展），
// 必须在包含前定义 _USE_MATH_DEFINES。
#ifndef M_PI
#  define M_PI 3.14159265358979323846
#endif

namespace ip {

QVector<SimTagSpec> DeviceSimulator::defaultTags()
{
    // 与 sql/0001_init.sql 的种子点位保持一致
    return {
        {QStringLiteral("temp"),      QStringLiteral("温度"),     QStringLiteral("°C"),    0,  0.0,  120.0,  65.0, 8.0,  40.0, 0.0,  false},
        {QStringLiteral("pressure"),  QStringLiteral("压力"),     QStringLiteral("kPa"),   1,  0.0,  500.0, 260.0, 25.0, 25.0, 1.1,  false},
        {QStringLiteral("speed"),     QStringLiteral("转速"),     QStringLiteral("rpm"),   2,  0.0, 3000.0,1500.0,180.0, 18.0, 2.3,  false},
        {QStringLiteral("current"),   QStringLiteral("电流"),     QStringLiteral("A"),     3,  0.0,   50.0,  22.0,  3.5, 33.0, 0.6,  false},
        {QStringLiteral("voltage"),   QStringLiteral("电压"),     QStringLiteral("V"),     4,  0.0,  400.0, 380.0,  4.0, 60.0, 0.0,  false},
        {QStringLiteral("vibration"), QStringLiteral("振动"),     QStringLiteral("mm/s"),  5,  0.0,   20.0,   3.2,  0.8, 12.0, 4.0,  false},
        {QStringLiteral("flow"),      QStringLiteral("流量"),     QStringLiteral("L/min"), 6,  0.0,  200.0,  95.0, 12.0, 45.0, 2.0,  false},
        {QStringLiteral("level"),     QStringLiteral("液位"),     QStringLiteral("%"),     7,  0.0,  100.0,  62.0,  6.0, 90.0, 0.0,  false},
        {QStringLiteral("power"),     QStringLiteral("功率"),     QStringLiteral("kW"),    8,  0.0,  100.0,  48.0,  5.0, 28.0, 1.5,  false},
        {QStringLiteral("run"),       QStringLiteral("运行状态"), QStringLiteral(""),      9,  0.0,    1.0,   1.0,  0.0,  1.0, 0.0,  true},
    };
}

DeviceSimulator::DeviceSimulator(QObject *parent)
    : QObject(parent)
    , m_tags(defaultTags())
    , m_values(m_tags.size(), 0.0)
{
}

DeviceSimulator::~DeviceSimulator()
{
    stop();
}

bool DeviceSimulator::start(const QString &host, quint16 port)
{
    stop();

    m_server = new QModbusTcpServer(this);

    // Modbus 数据表：保持寄存器 0..N
    QModbusDataUnitMap map;
    map.insert(QModbusDataUnit::HoldingRegisters,
               QModbusDataUnit(QModbusDataUnit::HoldingRegisters, 0,
                               static_cast<quint16>(m_tags.size())));
    if (!m_server->setMap(map)) {
        m_error = QStringLiteral("setMap failed");
        qCCritical(lcAcq) << m_error;
        delete m_server;
        m_server = nullptr;
        return false;
    }

    m_server->setServerAddress(m_unitId);
    m_server->setConnectionParameter(QModbusDevice::NetworkPortParameter, port);
    m_server->setConnectionParameter(QModbusDevice::NetworkAddressParameter, host);

    if (!m_server->connectDevice()) {
        m_error = m_server->errorString();
        qCCritical(lcAcq) << "simulator cannot listen on" << host << port << ":" << m_error;
        delete m_server;
        m_server = nullptr;
        return false;
    }

    m_values.fill(0.0);
    m_elapsedSec = 0.0;

    m_timer = new QTimer(this);
    m_timer->setInterval(static_cast<int>(m_tickSec * 1000));   // 100ms
    m_timer->setTimerType(Qt::PreciseTimer);
    connect(m_timer, &QTimer::timeout, this, &DeviceSimulator::tick);
    m_timer->start();

    qCInfo(lcAcq) << "simulator" << m_deviceCode << "listening on" << host << port
                  << "unitId" << m_unitId << "tags" << m_tags.size();
    emit started();
    return true;
}

void DeviceSimulator::stop()
{
    if (m_timer) {
        m_timer->stop();
        m_timer->deleteLater();
        m_timer = nullptr;
    }
    if (m_server) {
        m_server->disconnectDevice();
        m_server->deleteLater();
        m_server = nullptr;
        emit stopped();
    }
}

bool DeviceSimulator::isRunning() const
{
    return m_server != nullptr && m_timer != nullptr && m_timer->isActive();
}

double DeviceSimulator::computeValue(const SimTagSpec &spec, int index, double t) const
{
    Q_UNUSED(index)

    if (spec.discrete) {
        // 开关量：每 60 秒翻转一次
        return (static_cast<int>(t / 60.0) % 2 == 0) ? 1.0 : 0.0;
    }

    // 主信号：正弦
    const double omega = 2.0 * M_PI / spec.periodSec;
    double v = spec.base + spec.amplitude * std::sin(omega * t + spec.phase);

    // 叠加低频漂移，让曲线不像教科书里的完美正弦
    v += spec.amplitude * 0.25 * std::sin(omega * 0.13 * t + spec.phase * 0.7);

    // 噪声
    v += QRandomGenerator::global()->bounded(200) / 1000.0 - 0.1;

    return v;
}

void DeviceSimulator::tick()
{
    m_elapsedSec += m_tickSec;

    for (int i = 0; i < m_tags.size(); ++i) {
        const SimTagSpec &spec = m_tags.at(i);
        double v = computeValue(spec, i, m_elapsedSec);

        // ---- 故障注入：过热 ----
        // 线性爬升到目标值并保持，用于演示 HighLimit 报警
        if (m_overheatActive && spec.code == QLatin1String("temp")) {
            m_overheatProgress = std::min(1.0, m_overheatProgress + m_tickSec / 20.0);
            v = spec.base + (m_overheatTarget - spec.base) * m_overheatProgress;
        }

        // ---- 故障注入：噪声尖峰 ----
        if (m_noiseActive) {
            const double spike = (QRandomGenerator::global()->bounded(2000) / 1000.0 - 1.0)
                                 * m_noiseAmplitude;
            v += spike;
        }

        // 钳到寄存器能表达的范围内（无符号 16 位）
        v = std::max(0.0, std::min(65535.0, v));
        m_values[i] = v;
    }

    // 故障计时
    if (m_overheatActive) {
        m_overheatRemaining -= m_tickSec;
        if (m_overheatRemaining <= 0.0) {
            m_overheatActive = false;
            m_overheatProgress = 0.0;
            qCInfo(lcAcq) << "simulator: overheat injection ended";
        }
    }
    if (m_noiseActive) {
        m_noiseRemaining -= m_tickSec;
        if (m_noiseRemaining <= 0.0) {
            m_noiseActive = false;
            qCInfo(lcAcq) << "simulator: noise injection ended";
        }
    }

    writeRegisters();
    emit ticked();
}

void DeviceSimulator::writeRegisters()
{
    if (!m_server)
        return;

    QVector<quint16> regs;
    regs.reserve(m_tags.size());
    for (double v : m_values)
        regs.append(static_cast<quint16>(v + 0.5));

    m_server->setData(QModbusDataUnit(QModbusDataUnit::HoldingRegisters, 0, regs));
}

void DeviceSimulator::injectOverheat(double targetValue, int seconds)
{
    m_overheatActive = true;
    m_overheatTarget = targetValue;
    m_overheatRemaining = seconds;
    m_overheatProgress = 0.0;
    qCInfo(lcAcq) << "simulator: overheat injection →" << targetValue << "for" << seconds << "s";
}

void DeviceSimulator::injectNoise(double amplitude, int seconds)
{
    m_noiseActive = true;
    m_noiseAmplitude = amplitude;
    m_noiseRemaining = seconds;
    qCInfo(lcAcq) << "simulator: noise injection ±" << amplitude << "for" << seconds << "s";
}

void DeviceSimulator::clearInjection()
{
    m_overheatActive = false;
    m_noiseActive = false;
    m_overheatProgress = 0.0;
    qCInfo(lcAcq) << "simulator: injections cleared";
}

double DeviceSimulator::currentValue(int index) const
{
    if (index < 0 || index >= m_values.size())
        return 0.0;
    return m_values.at(index);
}

} // namespace ip
