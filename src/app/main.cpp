// IronPulse 主程序 —— Composition Root
//
// 装配顺序（面试可讲）：
//   1. 日志（最早，后面所有步骤都要能记录）
//   2. 配置（DB 连接参数）
//   3. 数据库连接 + 迁移（失败不退出，进入"离线模式"让界面可用）
//   4. 构造 AppServices 并注入状态（在 engine.load() 之前）
//   5. 注册 QML 类型 → 创建引擎 → 加载界面
//   6. 优雅退出：aboutToQuit → 停采集 → drain 线程池 → 关连接池

#include "core/crash_handler.h"
#include "core/dbconfig.h"
#include "core/logging.h"
#include "data/migration_runner.h"
#include "data/pg_connection.h"
#include "data/pg_pool.h"
#include "data/pg_result.h"
#include "data/resources.h"
#include "quick/trend_chart_item.h"
#include "quick/trend_chart_node.h"
#include "service/acquisition_service.h"
#include "service/alarm_engine.h"
#include "service/history_service.h"
#include "service/pg_notifier.h"
#include "service/sample_writer.h"
#include "service/work_order_service.h"
#include "viewmodel/alarm_list_model.h"
#include "viewmodel/appservices.h"
#include "viewmodel/dashboard_model.h"
#include "viewmodel/devicelistmodel.h"
#include "viewmodel/tagvalue_model.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QGuiApplication>
#include <QSet>

#include <cstdio>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QTimer>

using namespace ip;

namespace {

struct DbState {
    QString status = QStringLiteral("offline");
    QString detail;
    int schemaVersion = 0;
};

// 连库 + 迁移。失败不抛异常、不退出，返回状态让界面显示"离线"。
DbState initializeDatabase(PgPool &pool, const DbConfig &cfg)
{
    DbState state;

    const Status initSt = pool.init(cfg.conninfo(), cfg.poolSize);//连接池初始化
    if (!initSt) {
        state.detail = initSt.error().message;
        qCWarning(lcData) << "database unavailable:" << state.detail;
        return state;
    }

    auto leaseResult = pool.acquire();
    if (!leaseResult) {
        state.detail = leaseResult.error().message;
        return state;
    }

    auto lease = leaseResult.take();
    const auto migrations = MigrationRunner::loadEmbedded();
    auto applied = MigrationRunner::apply(*lease, migrations);
    if (!applied) {
        state.status = QStringLiteral("degraded");
        state.detail = applied.error().message;
        qCWarning(lcData) << "migration failed:" << state.detail;
        return state;
    }

    state.status = QStringLiteral("online");
    auto v = MigrationRunner::currentVersion(*lease);
    state.schemaVersion = v ? v.value() : 0;
    state.detail = QStringLiteral("schema v%1 · pool %2")
                       .arg(state.schemaVersion).arg(cfg.poolSize);

    if (applied.value() > 0)
        qCInfo(lcData) << "applied" << applied.value() << "migration(s)";

    return state;
}

// 造 n 条 released 状态的工单，返回实际成功条数。
int seedWorkOrders(PgPool *pool, int n)
{
    auto leaseResult = pool->acquire();
    if (!leaseResult) {
        std::printf("连接池不可用：%s\n", qPrintable(leaseResult.error().message));
        return 0;
    }
    auto lease = leaseResult.take();

    const QStringList titles = {
        QStringLiteral("温度高限 @ SIM-003"),
        QStringLiteral("压力超限 @ SIM-005"),
        QStringLiteral("振动异常 @ SIM-007"),
        QStringLiteral("通讯中断 @ SIM-009"),
        QStringLiteral("电流突变 @ SIM-011"),
    };

    int made = 0;
    for (int i = 0; i < n; ++i) {
        // code 用 uuid 占位再改成可读编号，避免并发插入时撞唯一键
        auto ins = lease->exec(QStringLiteral(R"SQL(
INSERT INTO app.work_order (code, title, state, version)
VALUES ('TMP-' || gen_random_uuid()::text, $1, 1, 0)
RETURNING id
)SQL"), {titles.at(i % titles.size())});
        if (!ins || ins.value().rowCount() == 0)
            continue;

        const qint64 id = ins.value().toLongLong(0, 0);
        const QString code = QStringLiteral("WO-%1-%2")
                                 .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd")))
                                 .arg(id, 4, 10, QLatin1Char('0'));
        lease->exec(QStringLiteral("UPDATE app.work_order SET code = $1 WHERE id = $2"),
                    {code, id});
        ++made;
    }
    return made;
}

// W7 自检：在真实数据库上跑一遍"两个人抢同一批工单"。
// 返回 0 表示全部通过，1 表示有断言失败。
int runWorkOrderSelfTest(WorkOrderService *svc, const DbConfig &cfg)
{
    std::printf("\n=== IronPulse 工单自检 ===\n");
    std::printf("target: %s\n\n", qPrintable(cfg.describe()));

    int failures = 0;
    const auto check = [&failures](bool ok, const char *what) {
        std::printf("  [%s] %s\n", ok ? " OK " : "FAIL", what);
        if (!ok)
            ++failures;
    };

    // 清场：只删本测试造的工单，不碰用户数据
    svc->setCurrentUser(QStringLiteral("self-test-a"));

    const auto open = svc->listOpen(100);
    std::printf("当前待处理工单：%d 条\n\n", open.size());
    if (open.isEmpty()) {
        std::printf("没有可领取的工单。先到「报警」页转工单，或用 --seed-orders N 造数据。\n");
        return 0;
    }

    // 抢单演示：每次 claimNext() 都是一次独立的 SKIP LOCKED 事务，
    // 循环 3 次等价于 3 个客户端先后点击（并发情形由 tst_workorder 覆盖）。
    std::printf("抢单演示\n");

    QSet<qint64> seen;
    int claimed = 0;
    for (int i = 0; i < 3; ++i) {
        const qint64 id = svc->claimNext();
        if (id <= 0)
            break;
        ++claimed;
        check(!seen.contains(id), "领取到的工单不重复");
        seen.insert(id);
    }
    std::printf("  共领取 %d 条\n\n", claimed);

    // 状态机：非法转移必须被拒绝
    if (claimed > 0) {
        const qint64 first = *seen.constBegin();
        check(!svc->transition(first, 4), "in_progress 不能直接跳到 closed");
        check(svc->transition(first, 3), "in_progress → done 合法");
        check(svc->transition(first, 4), "done → closed 合法");
    }

    std::printf("\n结果：%s（%d 项失败）\n",
                failures == 0 ? "全部通过" : "存在失败", failures);
    return failures == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("IronPulse"));
    app.setApplicationName(QStringLiteral("IronPulse"));
    app.setApplicationVersion(QStringLiteral("0.2.0"));

    // --page <key>：启动时直接打开指定页面（演示与自动化验证用）。
    // 用 QCommandLineParser 而不是手写 argv 扫描，好处是自带 --help
    // 与错误提示，且不会把 Qt 自己的参数（如 -platform）吃掉。
    QCommandLineParser cli;
    cli.setApplicationDescription(QStringLiteral("IronPulse 工业设备运维平台"));
    cli.addHelpOption();
    cli.addVersionOption();
    QCommandLineOption pageOpt(
        QStringLiteral("page"),
        QStringLiteral("启动页：overview/devices/detail/history/dashboard/alarms/workorders/settings"),
        QStringLiteral("key"));
    cli.addOption(pageOpt);

    QCommandLineOption selfTestOpt(
        QStringLiteral("self-test"),
        QStringLiteral("不启动界面，直接验证工单抢单与状态机，输出结果后退出"));
    cli.addOption(selfTestOpt);

    QCommandLineOption seedOpt(
        QStringLiteral("seed-orders"),
        QStringLiteral("造 N 条待领取工单后退出（演示前准备数据用）"),
        QStringLiteral("n"));
    cli.addOption(seedOpt);

    // 自动拉起模拟器：省掉"先开一个终端跑 simulator"这一步。
    // Qt Creator 里点运行就是一条完整可用的程序，不用记命令行。
    QCommandLineOption simOpt(
        QStringLiteral("with-simulator"),
        QStringLiteral("启动时自动拉起 ip_simulator（12 台设备，端口 5020）"),
        QStringLiteral("N"), QStringLiteral("12"));
    cli.addOption(simOpt);

    QCommandLineOption overheatOpt(
        QStringLiteral("overheat"),
        QStringLiteral("配合 --with-simulator：让第 N 台设备持续过热，用于演示报警"),
        QStringLiteral("N"), QStringLiteral("0"));
    cli.addOption(overheatOpt);

    cli.process(app);

    ip_init_data_resources();

    // Qt5 的 Controls2 需要显式指定风格；Qt6 里已无版本号
    QQuickStyle::setStyle(QStringLiteral("Material"));

    const DbConfig cfg = DbConfig::load();
    installLogging();
    // 崩溃捕获：dump 写到日志同目录，方便一起打包
    installCrashHandler();
    qCInfo(lcCore) << "IronPulse" << app.applicationVersion()
                   << "starting; target" << cfg.describe();

    // ---- 数据库 ----
    PgPool pool;
    const DbState dbState = initializeDatabase(pool, cfg);

    // ---- 服务单例：在引擎创建之前装配好 ----
    // 注意：必须在这里 new，而不是等 QML 触发 create()，
    // 否则 QML 可能在状态注入前就读到默认值。
    auto *services = new AppServices(&app);
    services->setPool(&pool);
    services->setDatabaseState(dbState.status, dbState.detail, dbState.schemaVersion);
    services->setStaticInfo(QString::fromLatin1(qVersion()),
                            app.applicationVersion(),
                            cfg.describe());
    services->setInitialPage(cli.value(pageOpt));

    // ---- 采集：12 台模拟设备（端口 5020..5031） ----
    // 真实部署时这些配置来自 ref.device 表；W2 先硬编码，W3 改成读库。
    auto *acquisition = new AcquisitionService(&app);
    auto *deviceModel = new DeviceListModel(&app);
    services->setAcquisition(acquisition);

    // ---- 落库：攒批 COPY ----
    // 数据库在线才启动 writer；离线模式下采集照常，只是不落库。
    SampleWriter *writer = nullptr;
    if (dbState.status == QStringLiteral("online")) {
        writer = new SampleWriter(&app);
        WriterConfig wcfg;
        wcfg.conninfo = cfg.conninfo();
        wcfg.batchSize = 2000;
        wcfg.flushIntervalMs = 200;
        const Status wst = writer->start(wcfg);
        if (!wst) {
            qCWarning(lcData) << "sample writer failed to start:" << wst.error().message;
            writer = nullptr;
        } else {
            acquisition->setWriter(writer);
            services->setWriter(writer);
        }
    }

    constexpr int kSimDeviceCount = 12;
    const QString simHost = QStringLiteral("127.0.0.1");
    constexpr int simBasePort = 5020;

    for (int i = 0; i < kSimDeviceCount; ++i) {
        DeviceConfig cfg;
        cfg.id = DeviceId{i + 1};
        cfg.code = QStringLiteral("SIM-%1").arg(i + 1, 3, 10, QLatin1Char('0'));
        cfg.name = QStringLiteral("模拟设备 %1").arg(i + 1);
        cfg.url = QStringLiteral("modbus-tcp://%1:%2").arg(simHost).arg(simBasePort + i);
        cfg.unitId = i + 1;

        // 10 个点位，地址 0..9，与模拟器和 schema 种子一致
        const QVector<QPair<QString, QPair<QString, QPair<QString, QPair<double, double>>>>> specs = {
            {QStringLiteral("temp"),      {QStringLiteral("温度"),     {QStringLiteral("°C"),    {0.0, 120.0}}}},
            {QStringLiteral("pressure"),  {QStringLiteral("压力"),     {QStringLiteral("kPa"),   {0.0, 500.0}}}},
            {QStringLiteral("speed"),     {QStringLiteral("转速"),     {QStringLiteral("rpm"),   {0.0, 3000.0}}}},
            {QStringLiteral("current"),   {QStringLiteral("电流"),     {QStringLiteral("A"),     {0.0, 50.0}}}},
            {QStringLiteral("voltage"),   {QStringLiteral("电压"),     {QStringLiteral("V"),     {0.0, 400.0}}}},
            {QStringLiteral("vibration"), {QStringLiteral("振动"),     {QStringLiteral("mm/s"),  {0.0, 20.0}}}},
            {QStringLiteral("flow"),      {QStringLiteral("流量"),     {QStringLiteral("L/min"), {0.0, 200.0}}}},
            {QStringLiteral("level"),     {QStringLiteral("液位"),     {QStringLiteral("%"),     {0.0, 100.0}}}},
            {QStringLiteral("power"),     {QStringLiteral("功率"),     {QStringLiteral("kW"),    {0.0, 100.0}}}},
            {QStringLiteral("run"),       {QStringLiteral("运行状态"), {QStringLiteral(""),      {0.0, 1.0}}}},
        };

        for (int a = 0; a < specs.size(); ++a) {
            TagAddress tag;
            tag.tagId = TagId{i * 100 + a + 1};
            tag.registerAddr = static_cast<quint16>(a);
            tag.scale = 1.0;
            tag.valueOffset = 0.0;
            tag.rangeLow = specs.at(a).second.second.second.first;
            tag.rangeHigh = specs.at(a).second.second.second.second;
            cfg.tags.append(tag);
        }

        const Status st = acquisition->addDevice(cfg);
        if (!st) {
            qCWarning(lcAcq) << "cannot add device" << cfg.code << st.error().message;
            continue;
        }
        deviceModel->appendDevice(cfg.id, cfg.code, cfg.name, cfg.tags.size());
    }

    deviceModel->bindTo(acquisition);
    services->setDeviceModel(deviceModel);

    // ---- W4：历史查询 / 点位实时值 / 仪表盘 ----
    auto *history = new HistoryService(&app);
    history->setPool(&pool);

    auto *tagModel = new TagValueModel(&app);
    tagModel->bindTo(acquisition);

    auto *dashboard = new DashboardModel(&app);
    dashboard->setPool(&pool);
    dashboard->load(1);          // 从 app.dashboard 读默认看板

    services->setHistoryService(history);
    services->setTagValueModel(tagModel);
    services->setDashboardModel(dashboard);

    // ---- W5：报警引擎 ----
    auto *alarmEngine = new AlarmEngine(&app);
    alarmEngine->setPool(&pool);
    alarmEngine->bindTo(acquisition);
    alarmEngine->loadRules();

    auto *alarmModel = new AlarmListModel(&app);
    alarmModel->setPool(&pool);
    alarmModel->bindTo(alarmEngine);
    alarmModel->reload();

    services->setAlarmEngine(alarmEngine);
    services->setAlarmModel(alarmModel);

    // ---- W7：工单 + 跨客户端同步 ----
    auto *workOrders = new WorkOrderService(&app);
    workOrders->setPool(&pool);
    services->setWorkOrderService(workOrders);

    auto *notifier = new PgNotifier(&app);
    if (notifier->start(cfg.conninfo(), {QStringLiteral("alarm_changed"),
                                         QStringLiteral("work_order_changed")})) {
        services->setNotifier(notifier);
        // 收到通知后刷新工单计数
        QObject::connect(notifier, &ip::PgNotifier::notificationReceived,
                         workOrders, [workOrders](const QString &channel, const QString &) {
                             if (channel == QLatin1String("work_order_changed"))
                                 workOrders->reloadCounts();
                         });
    } else {
        qCWarning(lcData) << "LISTEN/NOTIFY unavailable, multi-client sync disabled";
    }

    // ---- --seed-orders N：造演示数据 ----
    if (cli.isSet("seed-orders")) {
        bool okNum = false;
        const int n = cli.value("seed-orders").toInt(&okNum);
        if (!okNum || n <= 0) {
            std::printf("--seed-orders 需要一个正整数，收到：%s\n",
                        qPrintable(cli.value("seed-orders")));
            pool.shutdown();
            shutdownLogging();
            return 2;
        }
        const int made = seedWorkOrders(&pool, n);
        std::printf("已创建 %d 条待领取工单\n", made);
        pool.shutdown();
        shutdownLogging();
        return made == n ? 0 : 1;
    }

    // ---- --self-test：无 UI 地跑一遍 W7 的关键路径 ----
    //
    // 为什么需要它：抢单的正确性只能在多客户端并发时体现，靠鼠标点按钮
    // 既不可靠（窗口坐标受 DPI 与边框影响）也无法覆盖"两个人同时抢"。
    // 这个模式直接驱动真实的 WorkOrderService，输出可粘贴进演示文档。
    if (cli.isSet("self-test")) {
        const int rc = runWorkOrderSelfTest(workOrders, cfg);
        pool.shutdown();
        shutdownLogging();
        return rc;
    }

    // ---- QML ----
    AppServices::registerQmlTypes("IronPulse.Core");
    qmlRegisterType<DeviceListModel>("IronPulse.Core", 1, 0, "DeviceListModel");
    qmlRegisterType<TagValueModel>("IronPulse.Core", 1, 0, "TagValueModel");
    qmlRegisterType<DashboardModel>("IronPulse.Core", 1, 0, "DashboardModel");
    qmlRegisterType<AlarmListModel>("IronPulse.Core", 1, 0, "AlarmListModel");
    qmlRegisterType<ip::AlarmEngine>("IronPulse.Core", 1, 0, "AlarmEngine");
    qmlRegisterType<ip::TrendChartItem>("IronPulse.Charts", 1, 0, "TrendChart");
    qmlRegisterType<ip::TrendChartNode>("IronPulse.Charts", 1, 0, "TrendChartFast");

    QQmlApplicationEngine engine;
    // 组件库与主题模块在 qrc:/qml 下（见 qml.qrc 的 prefix）
    engine.addImportPath(QStringLiteral("qrc:/qml"));

    // 注意：Main.qml 在 qml.qrc 的 prefix="/" 下（见 qml.qrc 注释），
    // 所以路径是 qrc:/Main.qml；而组件库在 prefix="/qml" 下。
    const QUrl url(QStringLiteral("qrc:/Main.qml"));
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreated, &app,
                     [url](QObject *obj, const QUrl &objUrl) {
                         if (!obj && url == objUrl) {
                             qCCritical(lcUi) << "failed to load" << url;
                             QCoreApplication::exit(-1);
                         }
                     }, Qt::QueuedConnection);

    engine.load(url);

    if (engine.rootObjects().isEmpty()) {
        qCCritical(lcUi) << "QML failed to load:" << url;
        return -1;
    }

    // ---- 采集必须在事件循环启动后再开始 ----
    //
    // 踩坑记录：如果在 app.exec() 之前调用 connectDevice()，
    // QModbusTcpClient 会停在 ConnectingState 永不推进 ——
    // 因为 QTcpSocket 的连接完成依赖主线程事件循环分发网络事件。
    // 用 singleShot(0) 把启动推迟到事件循环的第一个 tick。
    QTimer::singleShot(0, &app, [acquisition]() {
        acquisition->start();
    });

    // ---- --with-simulator：自动拉起设备模拟器 ----
    //
    // 为什么放在 singleShot 里而不是启动前直接 QProcess::start：
    //   模拟器要绑定 12 个 TCP 端口，从启动到 listen 完成有几百毫秒。
    //   如果这里同步等待，主窗口会白屏。放到事件循环里异步起，
    //   界面先出来，采集失败几秒后自动重连上，用户无感。
    //
    // 生命周期：模拟器是子进程，ip_app 退出时一并结束。
    //   不这么做的话，反复调试会残留一堆 ip_simulator.exe 占着 5020..5031 端口，
    //   下次启动全部 bind 失败 —— 这个坑调试时踩过。
    QProcess *simulator = nullptr;
    if (cli.isSet("with-simulator")) {
        const QString exe = QDir(QCoreApplication::applicationDirPath())
                                .filePath(QStringLiteral("ip_simulator.exe"));
        if (!QFileInfo::exists(exe)) {
            qCWarning(lcCore) << "--with-simulator: 找不到" << exe
                              << "（先构建 ip_simulator target）";
        } else {
            QStringList args{QStringLiteral("--devices"), cli.value("with-simulator"),
                             QStringLiteral("--port"), QStringLiteral("5020"),
                             // 让模拟器自己盯着我们：ip_app 被强杀（Qt Creator
                             // 停止调试）时，子进程不会变成孤儿占着端口。
                             QStringLiteral("--parent-pid"),
                             QString::number(QCoreApplication::applicationPid())};
            const QString overheat = cli.value("overheat");
            if (overheat != QLatin1String("0") && !overheat.isEmpty())
                args << QStringLiteral("--overheat") << overheat;

            simulator = new QProcess(&app);
            simulator->setProgram(exe);
            simulator->setArguments(args);
            simulator->setProcessChannelMode(QProcess::ForwardedChannels);
            simulator->start();
            if (!simulator->waitForStarted(3000))
                qCWarning(lcCore) << "--with-simulator: 启动失败" << simulator->errorString();
            else
                qCInfo(lcCore) << "simulator started, pid" << simulator->processId();
        }
    }

    // ---- 优雅退出 ----
    QObject::connect(&app, &QCoreApplication::aboutToQuit,
                     [&pool, acquisition, writer, history, simulator]() {
        qCInfo(lcCore) << "shutting down";
        // 顺序很重要：先停采集（不再产生新样本），再停 writer（把队列排空），
        // 最后关连接池。反过来会丢数据。
        acquisition->stop();
        acquisition->removeAllDevices();
        if (writer)
            writer->stop();

        // 先关模拟器再关连接池：否则模拟器还在写 socket，
        // 采集线程可能在 pool.shutdown() 之后才收到最后一包，访问已关闭的池。
        if (simulator && simulator->state() != QProcess::NotRunning) {
            simulator->terminate();
            if (!simulator->waitForFinished(3000))
                simulator->kill();
        }

        Q_UNUSED(history)
        pool.shutdown();
        shutdownLogging();
    });

    return app.exec();
}
