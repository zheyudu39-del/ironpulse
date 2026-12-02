#pragma once

// CrashHandler —— Windows 未处理异常捕获 + MiniDump
//
// 面试可讲：
//   工业客户端现场崩溃时，用户只会说"它闪退了"。
//   没有 dump 就完全无法定位 —— 这是最贵的一类 bug。
//
// 实现：
//   SetUnhandledExceptionFilter 捕获未处理异常（访问违例、除零、栈溢出）
//   MiniDumpWriteDump 写出 minidump，包含崩溃时的线程栈
//
//   配合 PDB 符号文件，用 WinDbg / Visual Studio 打开 dump 即可看到
//   完整调用栈与局部变量。
//
// 局限（要诚实说明）：
//   * 只捕获"未处理异常"，捕获不到内存越界的静默损坏
//   * 只捕获主线程崩溃，其他线程崩溃也能捕获（全局过滤器）
//   * 不含堆内存内容（MiniDumpNormal），要分析内存需 MiniDumpWithFullMemory

#include <QString>

namespace ip {

// 安装崩溃处理器。dumpDir 为空则用 %TEMP%。
// 返回 false 表示安装失败（通常不影响程序继续运行）。
bool installCrashHandler(const QString &dumpDir = {});

// 手动生成一个 dump（测试用）
bool writeDump(const QString &path);

} // namespace ip
