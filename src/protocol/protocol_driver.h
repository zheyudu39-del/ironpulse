#pragma once

// IProtocolDriver —— 协议驱动的抽象接口
//
// 为什么抽这一层（面试可讲）：
//   * 现场设备可能用 Modbus TCP / Modbus RTU / OPC UA / 厂商私有协议。
//     上层（AcquisitionService）不应该知道具体协议。
//   * 测试时可以换成 FakeDriver，不需要起真实的 Modbus 服务器。
//   * W7 的 QPluginLoader 插件化只需实现这个接口。
//
// 线程模型：
//   driver 对象在工作线程里创建（moveToThread 之后），所有方法都在该线程调用。
//   samplesReady 信号由驱动线程发出，接收方（AcquisitionService）用 queued 连接。

#include "core/domain.h"
#include "core/result.h"

#include <QObject>
#include <QVector>
#include <memory>

namespace ip {

struct Endpoint {
    QString host;
    quint16 port = 502;
    int unitId = 1;          // Modbus 从站地址
    QString rawUrl;          // 原始配置串，用于日志
};

// 一个待采集的寄存器地址
struct TagAddress {
    TagId tagId;
    quint16 registerAddr = 0;
    double scale = 1.0;
    double valueOffset = 0.0;
    double rangeLow = 0.0;
    double rangeHigh = 0.0;
};

class IProtocolDriver : public QObject
{
    Q_OBJECT

public:
    explicit IProtocolDriver(QObject *parent = nullptr) : QObject(parent) {}
    ~IProtocolDriver() override = default;

    // 打开连接。返回失败时上层应进入 Reconnecting 状态并重试。
    virtual Status open(const Endpoint &endpoint) = 0;
    virtual void close() = 0;

    // 一次轮询：读取所有点位，结果通过 samplesReady 异步发出。
    // 注意是异步：Modbus 请求要走网络，不能阻塞调用方。
    virtual void poll(const QVector<TagAddress> &tags) = 0;

    virtual ConnState state() const = 0;
    virtual QString lastError() const = 0;

    // 驱动标识，用于日志与界面显示
    virtual QString name() const = 0;

signals:
    // 一批样本（一次轮询的结果）。批量而非逐点是关键：
    // 1200 样本/秒如果每个都发一次信号，接收方的事件循环会被打爆。
    void samplesReady(QVector<ip::Sample> batch);

    void stateChanged(ip::ConnState state, const QString &reason);
    void errorOccurred(const QString &message);
};

// 驱动工厂：按 endpoint 的协议前缀选择实现。
// "modbus-tcp://host:port" → ModbusTcpDriver
// "sim://"                 → SimDriver（进程内，用于无网络测试）
class DriverFactory
{
public:
    using Creator = std::function<std::unique_ptr<IProtocolDriver>()>;
    static void registerDriver(const QString &scheme, Creator creator);
    static std::unique_ptr<IProtocolDriver> create(const QString &url);
    static QStringList supportedSchemes();
};

} // namespace ip

Q_DECLARE_METATYPE(ip::ConnState)
Q_DECLARE_METATYPE(QVector<ip::Sample>)
