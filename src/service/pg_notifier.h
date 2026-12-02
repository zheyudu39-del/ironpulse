#pragma once

// PgNotifier —— PostgreSQL LISTEN/NOTIFY 的多客户端实时同步
//
// 场景：两个客户端同时开着报警页。A 确认了一条报警，
// B 的界面应当在 100ms 内看到状态变化，而不是等用户手动刷新。
//
// 为什么不用轮询：
//   1Hz 轮询 = 每分钟 60 次无用查询。10 个客户端就是 600 次。
//
// 三个必须处理的坑（面试重点）：
//
//   1. 监听连接不能进连接池。
//      LISTEN 是会话级状态，连接被借走/归还后监听就丢了。
//      必须独占一条连接，生命周期与程序一致。
//
//   2. payload 上限 8000 字节。
//      所以只推 id，不推完整内容 —— 客户端收到 id 后自己查。
//      这不是偷懒，是协议限制决定的。
//
//   3. 通知是"至多一次"，可能丢。
//      PG 的连接断开重连期间的通知全部丢失。
//      所以必须配合版本号补偿：收到通知 → 查最新 version → 比自己新才刷新。
//
// 实现：用 libpq 的 PQconsumeInput + PQnotifies 轮询。
//   为什么不用 QSocketNotifier：libpq 的 socket 在 Windows 上是 Winsock，
//   与 Qt 的事件循环集成需要额外适配，用定时器轮询更简单可靠。

#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

class QTimer;

namespace ip {

class PgConnection;

class PgNotifier : public QObject
{
    Q_OBJECT

public:
    explicit PgNotifier(QObject *parent = nullptr);
    ~PgNotifier() override;

    // 建立独立的监听连接（不进池）
    bool start(const QString &conninfo, const QStringList &channels);

    void stop();
    bool isListening() const;

    // 手动触发一次检查（测试用）
    int pollNow();

    Q_PROPERTY(int receivedCount READ receivedCount NOTIFY notificationReceived)
    int receivedCount() const { return m_received; }

signals:
    // channel: "alarm_changed" / "work_order_changed"
    // payload: 通常是被改对象的 id
    void notificationReceived(const QString &channel, const QString &payload);
    void connectionLost(const QString &reason);

private:
    // 返回本次处理的通知条数（0 表示没有新通知）
    int poll();

    std::unique_ptr<PgConnection> m_conn;
    QTimer *m_timer = nullptr;
    QStringList m_channels;
    int m_received = 0;
    bool m_warned = false;
};

} // namespace ip
