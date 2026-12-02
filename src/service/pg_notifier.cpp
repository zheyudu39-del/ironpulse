#include "service/pg_notifier.h"

#include "core/logging.h"
#include "data/pg_connection.h"

#include <QTimer>

#include <libpq-fe.h>

namespace ip {

PgNotifier::PgNotifier(QObject *parent)
    : QObject(parent)
{
}

PgNotifier::~PgNotifier()
{
    stop();
}

bool PgNotifier::start(const QString &conninfo, const QStringList &channels)
{
    stop();

    m_channels = channels;

    m_conn = std::make_unique<PgConnection>();
    const Status st = m_conn->open(conninfo);
    if (!st) {
        qCWarning(lcData) << "PgNotifier: cannot connect:" << st.error().message;
        return false;
    }

    // 逐个 LISTEN。注意：LISTEN 是会话级状态，
    // 这条连接从此刻起专用于监听，绝不借给别的地方用。
    for (const QString &ch : channels) {
        const Status lst = m_conn->execScript(QStringLiteral("LISTEN %1").arg(ch));
        if (!lst) {
            qCWarning(lcData) << "PgNotifier: LISTEN" << ch << "failed:" << lst.error().message;
            return false;
        }
    }

    // 200ms 轮询。对"界面刷新"这个场景足够（人眼感知阈值约 100ms）。
    // 更高频会增加 CPU 占用，收益不明显。
    m_timer = new QTimer(this);
    m_timer->setInterval(200);
    connect(m_timer, &QTimer::timeout, this, &PgNotifier::poll);
    m_timer->start();

    qCInfo(lcData) << "PgNotifier listening on" << channels.join(QStringLiteral(", "));
    return true;
}

void PgNotifier::stop()
{
    if (m_timer) {
        m_timer->stop();
        m_timer->deleteLater();
        m_timer = nullptr;
    }
    m_conn.reset();
}

bool PgNotifier::isListening() const
{
    return m_conn != nullptr && m_conn->isOpen();
}

int PgNotifier::pollNow()
{
    return poll();
}

int PgNotifier::poll()
{
    if (!m_conn || !m_conn->isOpen()) {
        if (!m_warned) {
            qCWarning(lcData) << "PgNotifier: connection lost";
            m_warned = true;
            emit connectionLost(QStringLiteral("监听连接已断开"));
        }
        return 0;
    }

    pg_conn *raw = m_conn->raw();

    // PQconsumeInput 读取 socket 上到达的数据（不阻塞）
    if (PQconsumeInput(raw) == 0) {
        qCWarning(lcData) << "PgNotifier: consume failed";
        emit connectionLost(QString::fromUtf8(PQerrorMessage(raw)));
        return 0;
    }

    int count = 0;
    // PQnotifies 逐个取走通知队列里的项
    while (PGnotify *n = PQnotifies(raw)) {
        const QString channel = QString::fromUtf8(n->relname);
        const QString payload = QString::fromUtf8(n->extra ? n->extra : "");
        PQfreemem(n);

        ++count;
        ++m_received;
        emit notificationReceived(channel, payload);
    }

    return count;
}

} // namespace ip
