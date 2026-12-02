#include "core/crash_handler.h"

#include "core/logging.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>

#ifdef Q_OS_WIN
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <dbghelp.h>
#  pragma comment(lib, "dbghelp.lib")
#endif

namespace ip {
namespace {

QString g_dumpDir;

#ifdef Q_OS_WIN

LONG WINAPI unhandledExceptionFilter(EXCEPTION_POINTERS *info)
{
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const QString path = QDir(g_dumpDir).filePath(QStringLiteral("ironpulse-crash-%1.dmp").arg(stamp));

    HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),
                              GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

    if (file != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei;
        mei.ThreadId = GetCurrentThreadId();
        mei.ExceptionPointers = info;
        mei.ClientPointers = FALSE;

        // MiniDumpWithIndirectlyReferencedMemory：包含栈上指针指向的内存，
        // 对定位"空指针解引用"这类问题很关键，代价是 dump 稍大
        const MINIDUMP_TYPE type = static_cast<MINIDUMP_TYPE>(
            MiniDumpWithDataSegs | MiniDumpWithHandleData |
            MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory);

        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                          type, &mei, nullptr, nullptr);
        CloseHandle(file);

        qCCritical(lcCore).noquote() << "CRASH: dump written to" << path
                                     << "exception code ="
                                     << QStringLiteral("0x%1")
                                            .arg(info->ExceptionRecord->ExceptionCode, 8, 16, QLatin1Char('0'));
    }

    // 返回 EXCEPTION_EXECUTE_HANDLER 让进程正常终止（不弹系统对话框）
    return EXCEPTION_EXECUTE_HANDLER;
}

#endif

} // namespace

bool installCrashHandler(const QString &dumpDir)
{
#ifdef Q_OS_WIN
    g_dumpDir = dumpDir.isEmpty() ? QDir::tempPath() : dumpDir;
    QDir().mkpath(g_dumpDir);

    SetUnhandledExceptionFilter(unhandledExceptionFilter);
    qCInfo(lcCore) << "crash handler installed, dumps ->" << g_dumpDir;
    return true;
#else
    Q_UNUSED(dumpDir)
    qCInfo(lcCore) << "crash handler not available on this platform";
    return false;
#endif
}

bool writeDump(const QString &path)
{
#ifdef Q_OS_WIN
    HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),
                              GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;

    const BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                                      MiniDumpNormal, nullptr, nullptr, nullptr);
    CloseHandle(file);
    return ok != FALSE;
#else
    Q_UNUSED(path)
    return false;
#endif
}

} // namespace ip
