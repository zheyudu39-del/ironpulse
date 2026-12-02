// ip_simulator —— 独立可执行的 Modbus TCP 设备模拟器
//
// 用法：
//   ip_simulator                            12 台设备，端口 5020 起，10Hz
//   ip_simulator --devices 4 --port 5020
//   ip_simulator --overheat 3               第 3 台持续过热（演示报警）
//   ip_simulator --noise 2 --noise-sec 20   第 2 台叠加尖峰（演示去抖）
//
// 为什么独立成 exe 而不是内嵌到主程序：
//   * 演示时可以"真的"杀掉它，让客户端展示断线重连
//   * 客户端崩溃不会带走模拟器，反之亦然
//   * 面试时可当场 `taskkill` 演示异常路径，比点按钮更有说服力

#include "core/logging.h"
#include "simulator/device_simulator.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QTimer>

#ifdef Q_OS_WIN
   // windows.h 默认定义 min/max 宏，会把 std::max(1, x) 展开成语法垃圾。
   // NOMINMAX 让它们不定义 —— 这是所有包含 windows.h 的 C++ 文件的标准做法。
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

#include <cstdio>
#include <memory>
#include <vector>

using namespace ip;

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("ip_simulator"));
    app.setApplicationVersion(QStringLiteral("0.2.0"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("IronPulse Modbus TCP 设备模拟器"));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption optDevices(QStringLiteral("devices"), QStringLiteral("设备数量"),
                                  QStringLiteral("n"), QStringLiteral("12"));
    QCommandLineOption optHost(QStringLiteral("host"), QStringLiteral("监听地址"),
                               QStringLiteral("addr"), QStringLiteral("127.0.0.1"));
    QCommandLineOption optPort(QStringLiteral("port"), QStringLiteral("起始端口（每台 +1）"),
                               QStringLiteral("p"), QStringLiteral("5020"));
    QCommandLineOption optInterval(QStringLiteral("interval"), QStringLiteral("采样间隔 ms"),
                                   QStringLiteral("ms"), QStringLiteral("100"));
    QCommandLineOption optOverheat(QStringLiteral("overheat"),
                                   QStringLiteral("对第 N 台注入过热（1-based，持续）"),
                                   QStringLiteral("n"));
    QCommandLineOption optNoise(QStringLiteral("noise"),
                                QStringLiteral("对第 N 台注入噪声（1-based）"),
                                QStringLiteral("n"));
    QCommandLineOption optNoiseSec(QStringLiteral("noise-sec"), QStringLiteral("噪声持续秒数"),
                                   QStringLiteral("s"), QStringLiteral("15"));
    QCommandLineOption optQuiet(QStringLiteral("quiet"), QStringLiteral("只输出错误"));
    // --parent-pid：由 ip_app 以 --with-simulator 拉起时传入。
    // 父进程被强杀（Qt Creator 停止调试、任务管理器结束进程）时，
    // terminate 信号根本发不出去，模拟器会残留并占着 5020..5031 端口，
    // 导致下次构建报 LNK1168「无法打开 ip_simulator.exe 进行写入」。
    // 这里定时检查父进程是否还活着，死了就自己退。
    QCommandLineOption optParentPid(QStringLiteral("parent-pid"),
                                    QStringLiteral("父进程 PID，父进程退出时本进程一并退出"),
                                    QStringLiteral("pid"));
    parser.addOptions({optDevices, optHost, optPort, optInterval,
                       optOverheat, optNoise, optNoiseSec, optQuiet, optParentPid});
    parser.process(app);

    if (parser.isSet(optQuiet))
        QLoggingCategory::setFilterRules(QStringLiteral("ip.*.debug=false\nip.*.info=false"));

    installLogging();

    const int deviceCount = std::max(1, parser.value(optDevices).toInt());
    const QString host = parser.value(optHost);
    const int basePort = parser.value(optPort).toInt();
    const int interval = std::max(20, parser.value(optInterval).toInt());

    std::vector<std::unique_ptr<DeviceSimulator>> sims;
    sims.reserve(static_cast<size_t>(deviceCount));

    int started = 0;
    for (int i = 0; i < deviceCount; ++i) {
        auto sim = std::make_unique<DeviceSimulator>();
        sim->setUnitId(i + 1);
        sim->setDeviceCode(QStringLiteral("SIM-%1").arg(i + 1, 3, 10, QLatin1Char('0')));

        const quint16 port = static_cast<quint16>(basePort + i);
        if (!sim->start(host, port)) {
            std::printf("FAILED to start device %d on %s:%d: %s\n",
                        i + 1, qPrintable(host), port, qPrintable(sim->errorString()));
            continue;
        }
        ++started;
        sims.push_back(std::move(sim));
    }

    if (started == 0) {
        std::printf("no device started, exiting\n");
        return 2;
    }

    // 故障注入（1-based 设备序号）
    if (parser.isSet(optOverheat)) {
        const int n = parser.value(optOverheat).toInt();
        if (n >= 1 && n <= started) {
            sims[n - 1]->injectOverheat(130.0, 3600);   // 持续 1 小时，够演示
            std::printf("device %d: overheat injection active\n", n);
        }
    }
    if (parser.isSet(optNoise)) {
        const int n = parser.value(optNoise).toInt();
        if (n >= 1 && n <= started) {
            sims[n - 1]->injectNoise(40.0, parser.value(optNoiseSec).toInt());
            std::printf("device %d: noise injection active for %s s\n",
                        n, qPrintable(parser.value(optNoiseSec)));
        }
    }

    std::printf("\nIronPulse simulator: %d device(s) on %s:%d..%d, %d ms/tick\n",
                started, qPrintable(host), basePort, basePort + started - 1, interval);
    std::printf("Press Ctrl+C to stop.\n\n");

    // 父进程守护：--parent-pid 给了就每 2 秒探活一次。
    // 用 OpenProcess 而不是等信号 —— 父进程被 TerminateProcess 强杀时
    // 不会有任何通知，只能主动轮询。
    if (parser.isSet(optParentPid)) {
        const DWORD parentPid = static_cast<DWORD>(parser.value(optParentPid).toUInt());
        if (parentPid != 0) {
            auto *watch = new QTimer(&app);
            watch->setInterval(2000);
            QObject::connect(watch, &QTimer::timeout, &app, [parentPid, &app]() {
#ifdef Q_OS_WIN
                HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
                if (!h) {
                    // 打不开说明进程已不存在
                    std::printf("parent process %lu gone, exiting\n",
                                static_cast<unsigned long>(parentPid));
                    app.quit();
                    return;
                }
                const DWORD w = WaitForSingleObject(h, 0);
                CloseHandle(h);
                if (w == WAIT_OBJECT_0) {
                    std::printf("parent process %lu exited, exiting\n",
                                static_cast<unsigned long>(parentPid));
                    app.quit();
                }
#else
                Q_UNUSED(parentPid)
#endif
            });
            watch->start();
            std::printf("watching parent pid %lu\n", static_cast<unsigned long>(parentPid));
        }
    }

    return app.exec();
}
