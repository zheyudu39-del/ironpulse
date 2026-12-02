#include "core/logging.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>

#include <cstdio>

Q_LOGGING_CATEGORY(ip::lcCore, "ip.core")
Q_LOGGING_CATEGORY(ip::lcData, "ip.data")
Q_LOGGING_CATEGORY(ip::lcAcq, "ip.acq")
Q_LOGGING_CATEGORY(ip::lcAlarm, "ip.alarm")
Q_LOGGING_CATEGORY(ip::lcUi, "ip.ui")

namespace ip {
namespace {

QMutex g_logMutex;
QFile g_logFile;
bool g_fileOk = false;
qint64 g_maxBytes = 8 * 1024 * 1024;

const char *levelName(QtMsgType t)
{
    switch (t) {
    case QtDebugMsg:    return "DEBUG";
    case QtInfoMsg:     return "INFO ";
    case QtWarningMsg:  return "WARN ";
    case QtCriticalMsg: return "ERROR";
    case QtFatalMsg:    return "FATAL";
    }
    return "?????";
}

void rotateIfNeeded()
{
    if (!g_fileOk || g_logFile.size() < g_maxBytes)
        return;
    const QString path = g_logFile.fileName();
    g_logFile.close();
    QFile::remove(path + QStringLiteral(".1"));
    QFile::rename(path, path + QStringLiteral(".1"));
    g_logFile.setFileName(path);
    g_fileOk = g_logFile.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
}

// 注意：这个函数会在任意线程被调用（采集线程、DB 线程、GUI 线程）
// 所以必须加锁，且不能做重活 —— 这就是为什么真实的异步日志会再套一层队列。
// 本工程写盘量小（不做逐点日志），一把锁足够，也便于讲解权衡。
void messageHandler(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    const QString line = QStringLiteral("%1 [%2] [t%3] %4: %5\n")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")),
             QString::fromLatin1(levelName(type)),
             QString::number(quintptr(QThread::currentThreadId())),
             QString::fromLatin1(ctx.category ? ctx.category : "default"),
             msg);

    QMutexLocker lock(&g_logMutex);
    if (g_fileOk) {
        g_logFile.write(line.toUtf8());
        g_logFile.flush();
        rotateIfNeeded();
    }
    // 同时保留控制台输出，方便开发时直接看
    std::fputs(line.toLocal8Bit().constData(), stderr);
}

} // namespace

bool installLogging(const QString &logFilePath, int maxBytes)
{
    qInstallMessageHandler(messageHandler);
    g_maxBytes = maxBytes;

    if (logFilePath.isEmpty())
        return false;

    const QFileInfo info(logFilePath);
    QDir().mkpath(info.absolutePath());

    QMutexLocker lock(&g_logMutex);
    g_logFile.setFileName(logFilePath);
    g_fileOk = g_logFile.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
    return g_fileOk;
}

void shutdownLogging()
{
    QMutexLocker lock(&g_logMutex);
    if (g_fileOk) {
        g_logFile.flush();
        g_logFile.close();
        g_fileOk = false;
    }
}

} // namespace ip
