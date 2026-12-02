#include "protocol/modbus_tcp_driver.h"

#include "core/logging.h"

#include <QModbusDataUnit>
#include <QModbusReply>
#include <QModbusTcpClient>

#include <algorithm>

namespace ip {

ModbusTcpDriver::ModbusTcpDriver(QObject *parent)
    : IProtocolDriver(parent)
{
}

ModbusTcpDriver::~ModbusTcpDriver()
{
    close();
}

Status ModbusTcpDriver::open(const Endpoint &endpoint)
{
    close();
    m_endpoint = endpoint;

    m_client = new QModbusTcpClient();
    m_client->setConnectionParameter(QModbusDevice::NetworkPortParameter, endpoint.port);
    m_client->setConnectionParameter(QModbusDevice::NetworkAddressParameter, endpoint.host);

    // 单次请求超时。10Hz 轮询下超时必须 < 100ms，否则请求会堆积。
    m_client->setTimeout(800);
    m_client->setNumberOfRetries(0);   // 重试由外层状态机做，避免双重重试

    connect(m_client, &QModbusClient::errorOccurred, this,
            [this](QModbusDevice::Error err) {
                if (err == QModbusDevice::NoError)
                    return;
                m_lastError = m_client->errorString();
                qCWarning(lcAcq) << "modbus error:" << m_lastError;
                emit errorOccurred(m_lastError);
            });

    connect(m_client, &QModbusClient::stateChanged, this, &ModbusTcpDriver::onStateChanged);

    setState(ConnState::Connecting, QStringLiteral("connecting to %1:%2")
                                        .arg(endpoint.host).arg(endpoint.port));

    if (!m_client->connectDevice()) {
        m_lastError = m_client->errorString();
        setState(ConnState::Fault, m_lastError);
        return makeStatus(ErrorCode::Unavailable, QStringLiteral("ModbusTcpDriver::open"),
                          m_lastError);
    }

    return Status::ok();
}

void ModbusTcpDriver::close()
{
    if (m_reply) {
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    if (m_client) {
        m_client->disconnectDevice();
        m_client->deleteLater();
        m_client = nullptr;
    }
    m_busy = false;
    if (m_state != ConnState::Disconnected)
        setState(ConnState::Disconnected);
}

void ModbusTcpDriver::onStateChanged(QModbusClient::State s)
{
    switch (s) {
    case QModbusClient::ConnectedState:
        m_consecutiveFailures = 0;
        setState(ConnState::Online);
        break;
    case QModbusClient::ConnectingState:
        setState(ConnState::Connecting);
        break;
    case QModbusClient::UnconnectedState:
        if (m_state == ConnState::Online || m_state == ConnState::Connecting)
            setState(ConnState::Reconnecting, QStringLiteral("connection lost"));
        break;
    }
}

void ModbusTcpDriver::setState(ConnState s, const QString &reason)
{
    if (m_state == s && reason.isEmpty())
        return;
    m_state = s;
    emit stateChanged(s, reason);
}

void ModbusTcpDriver::poll(const QVector<TagAddress> &tags)
{
    if (!m_client || m_client->state() != QModbusClient::ConnectedState)
        return;

    // 请求未完成时跳过本次轮询 —— 宁可降采样，也不要堆积请求
    if (m_busy)
        return;

    m_tags = tags;
    if (m_tags.isEmpty())
        return;

    // 合并成连续区间：找出最小/最大地址，一次读回来。
    // 真实场景会有"地址空洞"，那种情况应拆成多段；W2 假设点位连续。
    quint16 minAddr = m_tags.first().registerAddr;
    quint16 maxAddr = m_tags.first().registerAddr;
    for (const auto &t : m_tags) {
        minAddr = std::min(minAddr, t.registerAddr);
        maxAddr = std::max(maxAddr, t.registerAddr);
    }
    const quint16 count = static_cast<quint16>(maxAddr - minAddr + 1);

    QModbusDataUnit unit(QModbusDataUnit::HoldingRegisters, minAddr, count);
    m_reply = m_client->sendReadRequest(unit, m_endpoint.unitId);

    if (!m_reply) {
        m_lastError = m_client->errorString();
        emit errorOccurred(m_lastError);
        return;
    }

    if (m_reply->isFinished()) {
        // 广播地址会立即完成
        onReplyFinished();
        return;
    }

    m_busy = true;
    connect(m_reply, &QModbusReply::finished, this, &ModbusTcpDriver::onReplyFinished);
}

void ModbusTcpDriver::onReplyFinished()
{
    if (!m_reply)
        return;

    m_busy = false;
    auto *reply = m_reply;
    m_reply = nullptr;

    if (reply->error() != QModbusDevice::NoError) {
        ++m_consecutiveFailures;
        m_lastError = reply->errorString();
        emit errorOccurred(m_lastError);

        // 连续失败进入重连；单次失败（偶发丢包）只记日志不降级
        if (m_consecutiveFailures >= 3)
            setState(ConnState::Reconnecting, m_lastError);

        reply->deleteLater();
        return;
    }

    m_consecutiveFailures = 0;
    if (m_state != ConnState::Online)
        setState(ConnState::Online);

    const QModbusDataUnit unit = reply->result();
    const QVector<quint16> raw = unit.values();
    const quint16 baseAddr = static_cast<quint16>(unit.startAddress());

    QVector<Sample> batch;
    batch.reserve(m_tags.size());

    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (const TagAddress &tag : m_tags) {
        if (tag.registerAddr < baseAddr
            || tag.registerAddr >= baseAddr + raw.size()) {
            Sample s;
            s.tagId = tag.tagId;
            s.ts = now;
            s.value = 0.0;
            s.quality = Quality::Bad;      // 地址越界：数据不可用
            batch.append(s);
            continue;
        }

        const quint16 rawValue = raw.at(tag.registerAddr - baseAddr);
        const double engineering = rawValue * tag.scale + tag.valueOffset;

        Sample s;
        s.tagId = tag.tagId;
        s.ts = now;
        s.value = engineering;
        // 超出量程标为 Uncertain：值还在，但不可信
        s.quality = (engineering < tag.rangeLow || engineering > tag.rangeHigh)
                        ? Quality::Uncertain
                        : Quality::Good;
        batch.append(s);
    }

    reply->deleteLater();

    if (!batch.isEmpty())
        emit samplesReady(std::move(batch));
}

} // namespace ip
