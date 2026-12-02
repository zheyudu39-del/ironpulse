#pragma once

// ModbusTcpDriver —— 基于 QModbusTcpClient 的采集驱动
//
// 关键设计：
//   1. 轮询是"一次请求读全部点位"（连续寄存器合并成一个 read 请求），
//      而不是每个点位一个请求 —— 后者在 10 点位 × 12 设备时会产生 120 次往返。
//   2. 请求是异步的：sendReadRequest 立即返回，结果走 QModbusReply::finished。
//   3. 超时/重连由连接状态机处理，不在轮询里硬等。
//   4. 请求进行中不重复发起（m_busy 守卫），避免请求堆积。
//
// 面试可讲：Modbus 没有"批量读任意地址"的能力，只能读一段连续寄存器。
// 本驱动会把点位按地址排序后合并成若干连续区间（W2 简化：假设地址连续）。

#include "protocol/protocol_driver.h"

// QModbusClient 不能前向声明：槽函数签名里用到 QModbusClient::State，
// 这是嵌套枚举，编译器需要完整定义才能解析。QModbusReply 可以前向声明。
#include <QModbusClient>

class QModbusReply;

namespace ip {

class ModbusTcpDriver : public IProtocolDriver
{
    Q_OBJECT

public:
    explicit ModbusTcpDriver(QObject *parent = nullptr);
    ~ModbusTcpDriver() override;

    Status open(const Endpoint &endpoint) override;
    void close() override;
    void poll(const QVector<TagAddress> &tags) override;

    ConnState state() const override { return m_state; }
    QString lastError() const override { return m_lastError; }
    QString name() const override { return QStringLiteral("modbus-tcp"); }

private slots:
    void onReplyFinished();
    void onStateChanged(QModbusClient::State s);

private:
    void setState(ConnState s, const QString &reason = {});

    QModbusClient *m_client = nullptr;
    QModbusReply *m_reply = nullptr;
    Endpoint m_endpoint;
    QVector<TagAddress> m_tags;
    ConnState m_state = ConnState::Disconnected;
    QString m_lastError;
    bool m_busy = false;
    int m_consecutiveFailures = 0;
};

} // namespace ip
