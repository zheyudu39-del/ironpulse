#pragma once

// DeviceSimulator —— 模拟一台工业设备
//
// 每个点位用不同的信号发生器，让曲线看起来像真实设备：
//   温度   正弦 + 慢漂移 + 噪声
//   压力   正弦（相位不同）+ 噪声
//   转速   方波 + 斜坡
//   电流   跟随负载
//   开关量 0/1 翻转
//
// 故障注入（面试可演示的"异常路径"）：
//   injectOverheat()     温度持续爬升越限 → 触发 HighLimit 报警
//   injectDropout(sec)   模拟通讯中断 → 驱动进入 Reconnecting
//   injectNoise()        叠加尖峰，用来测试报警去抖是否有效

#include "core/domain.h"

#include <QObject>
#include <QVector>

class QModbusTcpServer;
class QTimer;

namespace ip {

struct SimTagSpec {
    QString code;
    QString name;
    QString unit;
    quint16 registerAddr = 0;
    double rangeLow = 0.0;
    double rangeHigh = 100.0;
    double base = 50.0;       // 基准值
    double amplitude = 10.0;  // 波动幅度
    double periodSec = 30.0;  // 周期
    double phase = 0.0;
    bool   discrete = false;  // true = 0/1 开关量
};

class DeviceSimulator : public QObject
{
    Q_OBJECT

public:
    explicit DeviceSimulator(QObject *parent = nullptr);
    ~DeviceSimulator() override;

    // 在 host:port 上启动 Modbus TCP 从站
    bool start(const QString &host, quint16 port);
    void stop();

    bool isRunning() const;
    QString errorString() const { return m_error; }

    // 设备配置
    void setUnitId(int unitId) { m_unitId = unitId; }
    int unitId() const { return m_unitId; }
    void setDeviceCode(const QString &code) { m_deviceCode = code; }
    QString deviceCode() const { return m_deviceCode; }

    // 默认 10 个点位（与 schema 种子数据一致）
    static QVector<SimTagSpec> defaultTags();

    // ---- 故障注入 ----
    Q_INVOKABLE void injectOverheat(double targetValue = 130.0, int seconds = 30);
    Q_INVOKABLE void injectNoise(double amplitude = 40.0, int seconds = 15);
    Q_INVOKABLE void clearInjection();

    // 当前值（供日志/测试检查）
    double currentValue(int index) const;

    // 采样一次并写入 Modbus 寄存器（默认 100ms 由内部定时器驱动）
    void tick();

signals:
    void started();
    void stopped();
    void ticked();

private:
    void writeRegisters();
    double computeValue(const SimTagSpec &spec, int index, double t) const;

    QModbusTcpServer *m_server = nullptr;
    QTimer *m_timer = nullptr;
    QVector<SimTagSpec> m_tags;
    QVector<double> m_values;

    int m_unitId = 1;
    QString m_deviceCode = QStringLiteral("SIM-001");
    QString m_error;
    double m_elapsedSec = 0.0;
    double m_tickSec = 0.1;

    // 故障注入状态
    bool m_overheatActive = false;
    double m_overheatTarget = 130.0;
    double m_overheatRemaining = 0.0;
    double m_overheatProgress = 0.0;

    bool m_noiseActive = false;
    double m_noiseAmplitude = 40.0;
    double m_noiseRemaining = 0.0;
};

} // namespace ip
