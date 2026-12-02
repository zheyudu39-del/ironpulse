#pragma once

// AppServices —— 暴露给 QML 的门面单例
//
// 为什么用 QML_SINGLETON + create() 而不是 setContextProperty（面试必答）：
//   setContextProperty 是字符串键、无类型检查：
//     * qmllint / qmlcachegen 看不到它，拼错名字只在运行时崩
//     * QML 侧是 var 类型，没有补全、没有编译期校验
//     * 作用域是全局的，无法做依赖注入与测试替换
//   QML_SINGLETON 走类型系统：
//     * import IronPulse.Core 1.0 之后 QML 侧有真实类型与属性补全
//     * 可以单测（C++ 侧直接构造）
//     * 依赖关系显式，Composition Root 一处装配
//
// Qt5 与 Qt6 的差异（迁移时要改的唯一一行）：
//   Qt5: static QObject *create(QQmlEngine *, QJSEngine *)   —— 返回裸指针
//   Qt6: static AppServices *create(QQmlEngine *, QJSEngine *) —— 返回具体类型
//   这里用 Qt5 签名，并用 QT_VERSION 宏在 Qt6 下自动切换。

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QVariantList>

// QML_ELEMENT / QML_SINGLETON 定义在 QtQml/qqml.h（通过 <QtQml> 引入）。
// 缺这个头文件时 MSVC 会报 "QML_SINGLETON: 未知重写说明符"。
#include <QtQml>

// WorkOrderService 定义在全局命名空间（见 work_order_service.h）
class WorkOrderService;

namespace ip {
class PgPool;
class AcquisitionService;
class SampleWriter;
class HistoryService;
class AlarmEngine;
class PgNotifier;
}

class AppServices : public QObject
{
    Q_OBJECT

    // Qt6：qt_add_qml_module() 会扫描这两个宏，自动生成类型注册。
    // Qt5：没有 qmltyperegistrar 的 CMake 集成，改由 registerQmlTypes()
    //      调用 qmlRegisterSingletonType()，复用同一个 create()。
    // 宏在 Qt5.15 已存在（只是没有自动接线），所以两边可以共用同一份头文件。
    QML_ELEMENT
    QML_SINGLETON

    // ---- 数据库状态（QML 直接绑定） ----
    Q_PROPERTY(QString dbStatus READ dbStatus NOTIFY dbStatusChanged)
    Q_PROPERTY(QString dbDetail READ dbDetail NOTIFY dbStatusChanged)
    Q_PROPERTY(bool dbConnected READ dbConnected NOTIFY dbStatusChanged)
    Q_PROPERTY(int schemaVersion READ schemaVersion NOTIFY dbStatusChanged)

    // ---- 运行环境 ----
    Q_PROPERTY(QString qtVersion READ qtVersion CONSTANT)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(QString dbTarget READ dbTarget CONSTANT)
    // 启动页（--page workorders）。空串表示默认首屏。
    Q_PROPERTY(QString initialPage READ initialPage CONSTANT)

    // ---- 采集状态 ----
    Q_PROPERTY(bool acquisitionRunning READ acquisitionRunning NOTIFY acquisitionChanged)
    Q_PROPERTY(int deviceCount READ deviceCount NOTIFY acquisitionChanged)
    Q_PROPERTY(int onlineDeviceCount READ onlineDeviceCount NOTIFY acquisitionChanged)
    Q_PROPERTY(qreal sampleRate READ sampleRate NOTIFY acquisitionStatsChanged)
    Q_PROPERTY(qlonglong samplesReceived READ samplesReceived NOTIFY acquisitionStatsChanged)
    Q_PROPERTY(qlonglong samplesDropped READ samplesDropped NOTIFY acquisitionStatsChanged)
    Q_PROPERTY(int bufferBacklog READ bufferBacklog NOTIFY acquisitionStatsChanged)
    Q_PROPERTY(QString simulatorUrl READ simulatorUrl NOTIFY acquisitionChanged)

    // ---- 落库状态 ----
    Q_PROPERTY(bool writerRunning READ writerRunning NOTIFY writerChanged)
    Q_PROPERTY(qreal writeRate READ writeRate NOTIFY writerStatsChanged)
    Q_PROPERTY(qlonglong rowsWritten READ rowsWritten NOTIFY writerStatsChanged)
    Q_PROPERTY(int writerQueueDepth READ writerQueueDepth NOTIFY writerStatsChanged)
    Q_PROPERTY(int writerBatches READ writerBatches NOTIFY writerStatsChanged)

    // ---- W4：历史查询与看板 ----
    Q_PROPERTY(QObject *historyService READ historyService CONSTANT)
    Q_PROPERTY(QObject *tagValueModel READ tagValueModel CONSTANT)
    Q_PROPERTY(QObject *dashboardModel READ dashboardModel CONSTANT)
    Q_PROPERTY(bool historyBusy READ historyBusy NOTIFY historyBusyChanged)
    Q_PROPERTY(qint64 lastQueryMs READ lastQueryMs NOTIFY lastQueryMsChanged)

    // ---- W5：报警 ----
    Q_PROPERTY(QObject *alarmModel READ alarmModel CONSTANT)
    Q_PROPERTY(QObject *alarmEngine READ alarmEngine CONSTANT)
    Q_PROPERTY(int activeAlarms READ activeAlarms NOTIFY alarmCountsChanged)
    Q_PROPERTY(int pendingAlarms READ pendingAlarms NOTIFY alarmCountsChanged)

    // ---- W7：工单与跨客户端同步 ----
    Q_PROPERTY(QObject *workOrderService READ workOrderService CONSTANT)
    Q_PROPERTY(int externalChangeCount READ externalChangeCount NOTIFY externalChangeCountChanged)

public:
    explicit AppServices(QObject *parent = nullptr);
    ~AppServices() override;

    // QML 引擎创建单例时调用。引擎不持有所有权（由 engine 管理生命周期）。
    static AppServices *create(QQmlEngine *engine, QJSEngine *jsEngine);

    // Qt5 专用：显式注册到给定 URI。Qt6 下是空操作（由 qt_add_qml_module 处理）。
    // 返回 false 表示注册失败（URI 非法或重复注册）。
    static bool registerQmlTypes(const char *uri = "IronPulse.Core");

    // Composition Root 在 main() 里注入依赖后调用。
    // 必须在 engine.load() 之前完成，否则 QML 拿到的是空服务。
    static AppServices *instance();

    // 注入连接池（不转移所有权）。pool 为 nullptr 表示离线模式。
    void setPool(ip::PgPool *pool);
    void setDatabaseState(const QString &status, const QString &detail, int schemaVersion);
    void setStaticInfo(const QString &qtVersion, const QString &appVersion, const QString &dbTarget);

    QString dbStatus() const { return m_dbStatus; }
    QString dbDetail() const { return m_dbDetail; }
    bool dbConnected() const { return m_dbStatus == QLatin1String("online"); }
    int schemaVersion() const { return m_schemaVersion; }
    QString qtVersion() const { return m_qtVersion; }
    QString appVersion() const { return m_appVersion; }
    QString dbTarget() const { return m_dbTarget; }
    QString initialPage() const { return m_initialPage; }
    // 命令行 --page <key> 指定启动页。空串表示默认首屏。
    void setInitialPage(const QString &key);

    bool acquisitionRunning() const { return m_acquisitionRunning; }
    int deviceCount() const { return m_deviceCount; }
    int onlineDeviceCount() const { return m_onlineDeviceCount; }
    qreal sampleRate() const { return m_sampleRate; }
    qlonglong samplesReceived() const { return m_samplesReceived; }
    qlonglong samplesDropped() const { return m_samplesDropped; }
    int bufferBacklog() const { return m_bufferBacklog; }
    QString simulatorUrl() const { return m_simulatorUrl; }

    // isRunning() 需要完整定义，所以放到 .cpp 里实现
    bool writerRunning() const;
    qreal writeRate() const { return m_writeRate; }
    qlonglong rowsWritten() const { return m_rowsWritten; }
    int writerQueueDepth() const { return m_writerQueueDepth; }
    int writerBatches() const { return m_writerBatches; }
    void setWriter(ip::SampleWriter *writer);

    QObject *historyService() const;
    QObject *tagValueModel() const;
    QObject *dashboardModel() const;
    bool historyBusy() const;
    qint64 lastQueryMs() const;

    void setHistoryService(ip::HistoryService *svc);
    void setTagValueModel(QObject *model);
    void setDashboardModel(QObject *model);

    QObject *alarmModel() const { return m_alarmModel; }
    QObject *alarmEngine() const;   // 定义在 .cpp（需要 AlarmEngine 完整类型）
    int activeAlarms() const;
    int pendingAlarms() const;
    void setAlarmEngine(ip::AlarmEngine *engine);
    void setAlarmModel(QObject *model);

    QObject *workOrderService() const;
    int externalChangeCount() const { return m_externalChangeCount; }
    void setWorkOrderService(WorkOrderService *svc);
    void setNotifier(ip::PgNotifier *notifier);

    // QML：把报警转成工单
    Q_INVOKABLE bool createWorkOrderFromAlarm(qint64 alarmId, const QString &title);

    // QML 命令：查询某点位的历史曲线
    Q_INVOKABLE int queryHistory(qint64 tagId, int hours, int buckets);
    // 当前选中的设备（0-based）
    Q_INVOKABLE void selectDevice(int index);
    Q_PROPERTY(int selectedDevice READ selectedDevice NOTIFY selectedDeviceChanged)
    int selectedDevice() const { return m_selectedDevice; }

    // 设备列表模型：由 Composition Root 创建并注入，QML 直接绑定。
    // 不要在 QML 里 new DeviceListModel —— 那样会得到第二个实例，
    // 与 main() 里 bindTo() 过采集服务的那个不同，列表永远是空的。
    Q_PROPERTY(QObject *deviceModel READ deviceModel NOTIFY deviceModelChanged)
    QObject *deviceModel() const { return m_deviceModel; }
    void setDeviceModel(QObject *model);

    // 供 QML 调用的命令入口（W2 起逐步加）
    Q_INVOKABLE bool reconnectDatabase();
    Q_INVOKABLE QVariantList poolStats() const;

    // 采集控制
    Q_INVOKABLE bool startAcquisition();
    Q_INVOKABLE void stopAcquisition();
    Q_INVOKABLE void setSimulatorUrl(const QString &url);

    // Composition Root 注入
    void setAcquisition(ip::AcquisitionService *service);

signals:
    void dbStatusChanged();
    void acquisitionChanged();
    void acquisitionStatsChanged();
    void deviceModelChanged();
    void writerChanged();
    void writerStatsChanged();
    void historyBusyChanged();
    void lastQueryMsChanged();
    void selectedDeviceChanged();
    void alarmCountsChanged();
    void externalChangeCountChanged();
    // 来自 PostgreSQL LISTEN/NOTIFY 的跨客户端变更
    void externalChange(const QString &channel, const QString &payload);

private:
    void refreshAcquisitionStats();

    ip::PgPool *m_pool = nullptr;
    ip::AcquisitionService *m_acquisition = nullptr;
    ip::SampleWriter *m_writer = nullptr;
    QObject *m_deviceModel = nullptr;

    qreal m_writeRate = 0.0;
    qlonglong m_rowsWritten = 0;
    int m_writerQueueDepth = 0;
    int m_writerBatches = 0;

    ip::HistoryService *m_history = nullptr;
    QObject *m_tagValueModel = nullptr;
    QObject *m_dashboardModel = nullptr;
    int m_selectedDevice = 0;

    ip::AlarmEngine *m_alarmEngine = nullptr;
    QObject *m_alarmModel = nullptr;

    WorkOrderService *m_workOrders = nullptr;
    int m_externalChangeCount = 0;

    bool m_acquisitionRunning = false;
    int m_deviceCount = 0;
    int m_onlineDeviceCount = 0;
    qreal m_sampleRate = 0.0;
    qlonglong m_samplesReceived = 0;
    qlonglong m_samplesDropped = 0;
    int m_bufferBacklog = 0;
    QString m_simulatorUrl = QStringLiteral("modbus-tcp://127.0.0.1:5020");
    qlonglong m_lastSampleCount = 0;
    QElapsedTimer m_rateTimer;

    QString m_dbStatus = QStringLiteral("offline");
    QString m_dbDetail;
    int m_schemaVersion = 0;

    QString m_qtVersion;
    QString m_appVersion;
    QString m_dbTarget;
    QString m_initialPage;
};
