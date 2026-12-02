#include "viewmodel/appservices.h"

#include "core/dbconfig.h"
#include "core/logging.h"
#include "data/migration_runner.h"
#include "data/pg_pool.h"
#include "service/acquisition_service.h"
#include "service/alarm_engine.h"
#include "service/history_service.h"
#include "service/pg_notifier.h"
#include "service/sample_writer.h"
#include "service/work_order_service.h"

#include <QQmlEngine>
#include <QTimer>
#include <QtQml>

#include <algorithm>

// 日志分类定义在 ip_core 里（Q_DECLARE_LOGGING_CATEGORY 只做声明），
// 这里包含 logging.h 才能拿到 ip::lcUi 的定义符号。
#include "core/logging.h"

namespace {
AppServices *g_instance = nullptr;
}

AppServices::AppServices(QObject *parent)
    : QObject(parent)
{
    g_instance = this;
    m_qtVersion = QString::fromLatin1(qVersion());
}

AppServices::~AppServices()
{
    if (g_instance == this)
        g_instance = nullptr;
}

AppServices *AppServices::create(QQmlEngine *engine, QJSEngine *jsEngine)
{
    Q_UNUSED(jsEngine)

    // 复用 Composition Root 已经构造好的实例，避免出现两个 AppServices
    // （那样 main() 里的状态注入就丢了）。
    if (!g_instance)
        g_instance = new AppServices();

    // 显式指定引擎所有权，避免引擎析构时重复 delete。
    // CppOwnership：由 C++ 管理生命周期（Composition Root 持有），
    // QML 只是引用。反过来用 JavaScriptOwnership 会在 GC 时删掉我们的对象。
    QQmlEngine::setObjectOwnership(g_instance, QQmlEngine::CppOwnership);
    Q_UNUSED(engine)
    return g_instance;
}

bool AppServices::registerQmlTypes(const char *uri)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    // Qt6：qt_add_qml_module() 扫描 QML_ELEMENT/QML_SINGLETON 自动注册，
    // 这里不需要做任何事。
    Q_UNUSED(uri)
    return true;
#else
    // Qt5：手动注册。用 qmlRegisterSingletonType 的 callback 重载，
    // 直接复用 create()，保证与 Qt6 的实例获取路径完全一致。
    const int id = qmlRegisterSingletonType<AppServices>(
        uri, 1, 0, "AppServices",
        [](QQmlEngine *engine, QJSEngine *jsEngine) -> QObject * {
            return AppServices::create(engine, jsEngine);
        });
    return id >= 0;
#endif
}

AppServices *AppServices::instance()
{
    return g_instance;
}

void AppServices::setPool(ip::PgPool *pool)
{
    m_pool = pool;
}

void AppServices::setDatabaseState(const QString &status, const QString &detail, int schemaVersion)
{
    if (m_dbStatus == status && m_dbDetail == detail && m_schemaVersion == schemaVersion)
        return;
    m_dbStatus = status;
    m_dbDetail = detail;
    m_schemaVersion = schemaVersion;
    emit dbStatusChanged();
}

void AppServices::setStaticInfo(const QString &qtVersion, const QString &appVersion,
                                const QString &dbTarget)
{
    m_qtVersion = qtVersion;
    m_appVersion = appVersion;
    m_dbTarget = dbTarget;
}

void AppServices::setInitialPage(const QString &key)
{
    m_initialPage = key;
}

bool AppServices::reconnectDatabase()
{
    if (!m_pool) {
        qCWarning(ip::lcUi) << "reconnectDatabase: no pool configured";
        return false;
    }
    auto leaseResult = m_pool->acquire();
    if (!leaseResult) {
        setDatabaseState(QStringLiteral("offline"), leaseResult.error().message, 0);
        return false;
    }
    auto lease = leaseResult.take();
    auto v = ip::MigrationRunner::currentVersion(*lease);
    setDatabaseState(QStringLiteral("online"),
                     QStringLiteral("pool %1").arg(m_pool->capacity()),
                     v ? v.value() : 0);
    return true;
}

void AppServices::setDeviceModel(QObject *model)
{
    if (m_deviceModel == model)
        return;
    m_deviceModel = model;
    emit deviceModelChanged();
}

void AppServices::setAcquisition(ip::AcquisitionService *service)
{
    m_acquisition = service;
    if (!m_acquisition)
        return;

    connect(m_acquisition, &ip::AcquisitionService::deviceStateChanged, this,
            [this](ip::DeviceId, ip::ConnState state, const QString &) {
                if (state == ip::ConnState::Online)
                    ++m_onlineDeviceCount;
                else
                    m_onlineDeviceCount = std::max(0, m_onlineDeviceCount - 1);
                emit acquisitionChanged();
            });

    // 统计刷新：1Hz 足够，不要跟 30Hz 快照同频
    auto *statsTimer = new QTimer(this);
    statsTimer->setInterval(1000);
    connect(statsTimer, &QTimer::timeout, this, &AppServices::refreshAcquisitionStats);
    statsTimer->start();

    m_rateTimer.start();
}

bool AppServices::startAcquisition()
{
    if (!m_acquisition)
        return false;
    m_acquisition->start();
    m_acquisitionRunning = true;
    emit acquisitionChanged();
    return true;
}

void AppServices::stopAcquisition()
{
    if (!m_acquisition)
        return;
    m_acquisition->stop();
    m_acquisitionRunning = false;
    emit acquisitionChanged();
}

void AppServices::setSimulatorUrl(const QString &url)
{
    if (m_simulatorUrl == url)
        return;
    m_simulatorUrl = url;
    emit acquisitionChanged();
}

bool AppServices::writerRunning() const
{
    return m_writer != nullptr && m_writer->isRunning();
}

QObject *AppServices::historyService() const
{
    return m_history;
}

QObject *AppServices::tagValueModel() const
{
    return m_tagValueModel;
}

QObject *AppServices::dashboardModel() const
{
    return m_dashboardModel;
}

bool AppServices::historyBusy() const
{
    return m_history != nullptr && m_history->busy();
}

qint64 AppServices::lastQueryMs() const
{
    return m_history != nullptr ? m_history->lastQueryMs() : 0;
}

void AppServices::setHistoryService(ip::HistoryService *svc)
{
    m_history = svc;
    if (!m_history)
        return;

    connect(m_history, &ip::HistoryService::busyChanged,
            this, &AppServices::historyBusyChanged);
    connect(m_history, &ip::HistoryService::seriesReady, this,
            [this](int, QVariantList, qint64) {
                emit lastQueryMsChanged();
            });
}

void AppServices::setTagValueModel(QObject *model)
{
    m_tagValueModel = model;
}

void AppServices::setDashboardModel(QObject *model)
{
    m_dashboardModel = model;
}

QObject *AppServices::alarmEngine() const
{
    return m_alarmEngine;
}

int AppServices::activeAlarms() const
{
    return m_alarmEngine != nullptr ? m_alarmEngine->activeCount() : 0;
}

int AppServices::pendingAlarms() const
{
    return m_alarmEngine != nullptr ? m_alarmEngine->pendingCount() : 0;
}

void AppServices::setAlarmEngine(ip::AlarmEngine *engine)
{
    m_alarmEngine = engine;
    if (!m_alarmEngine)
        return;

    // 报警数量变化直接转发给 QML
    connect(m_alarmEngine, &ip::AlarmEngine::countsChanged,
            this, &AppServices::alarmCountsChanged);
}

void AppServices::setAlarmModel(QObject *model)
{
    m_alarmModel = model;
}

QObject *AppServices::workOrderService() const
{
    return m_workOrders;
}

void AppServices::setWorkOrderService(WorkOrderService *svc)
{
    m_workOrders = svc;
}

void AppServices::setNotifier(ip::PgNotifier *notifier)
{
    if (!notifier)
        return;

    // LISTEN/NOTIFY → QML 信号。
    // 界面收到后自己决定刷新什么（报警页刷新报警，工单页刷新工单）。
    connect(notifier, &ip::PgNotifier::notificationReceived, this,
            [this](const QString &channel, const QString &payload) {
                ++m_externalChangeCount;
                emit externalChangeCountChanged();
                emit externalChange(channel, payload);
            });
}

bool AppServices::createWorkOrderFromAlarm(qint64 alarmId, const QString &title)
{
    return m_workOrders != nullptr && m_workOrders->createFromAlarm(alarmId, title);
}

int AppServices::queryHistory(qint64 tagId, int hours, int buckets)
{
    if (!m_history)
        return -1;
    return m_history->requestSeries(tagId, hours, buckets);
}

void AppServices::selectDevice(int index)
{
    if (m_selectedDevice == index)
        return;
    m_selectedDevice = index;
    emit selectedDeviceChanged();
}

void AppServices::setWriter(ip::SampleWriter *writer)
{
    m_writer = writer;
    emit writerChanged();
}

void AppServices::refreshAcquisitionStats()
{
    if (!m_acquisition)
        return;

    const auto s = m_acquisition->stats();

    // 采样率用两次统计的差值算，比累计值除以总时长更能反映当前状态
    const qint64 elapsedMs = m_rateTimer.restart();
    const qint64 delta = static_cast<qint64>(s.samplesIn) - m_lastSampleCount;
    m_lastSampleCount = static_cast<qint64>(s.samplesIn);

    if (elapsedMs > 0)
        m_sampleRate = static_cast<qreal>(delta) * 1000.0 / static_cast<qreal>(elapsedMs);

    m_samplesReceived = static_cast<qlonglong>(s.samplesIn);
    m_samplesDropped = static_cast<qlonglong>(s.samplesDropped);
    m_bufferBacklog = s.bufferBacklog;

    const auto states = m_acquisition->deviceStates();
    m_deviceCount = states.size();
    int online = 0;
    for (auto st : states) {
        if (st == ip::ConnState::Online)
            ++online;
    }
    m_onlineDeviceCount = online;

    emit acquisitionStatsChanged();
    emit acquisitionChanged();

    // 落库统计（与采集同频刷新，省一个定时器）
    if (m_writer) {
        const auto ws = m_writer->stats();
        m_writeRate = static_cast<qreal>(ws.rowsPerSecond);
        m_rowsWritten = static_cast<qlonglong>(ws.written);
        m_writerQueueDepth = ws.queueDepth;
        m_writerBatches = ws.batches;
        emit writerStatsChanged();
    }
}

QVariantList AppServices::poolStats() const
{
    QVariantList out;
    if (!m_pool)
        return out;

    QVariantMap m;
    m.insert(QStringLiteral("capacity"), m_pool->capacity());
    m.insert(QStringLiteral("available"), m_pool->available());
    m.insert(QStringLiteral("initialized"), m_pool->isInitialized());
    out.append(m);
    return out;
}
