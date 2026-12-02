#pragma once

// 分类日志 —— 面试可讲点：
//   * QLoggingCategory 让每个模块独立开关级别（QT_LOGGING_RULES="ip.db.debug=true"）
//   * 自定义 messageHandler 异步写盘，避免 IO 阻塞 GUI/采集线程
//   * 每行带线程 id 与毫秒时间戳，排障时能还原时序

#include <QLoggingCategory>

namespace ip {

Q_DECLARE_LOGGING_CATEGORY(lcCore)
Q_DECLARE_LOGGING_CATEGORY(lcData)
Q_DECLARE_LOGGING_CATEGORY(lcAcq)
Q_DECLARE_LOGGING_CATEGORY(lcAlarm)
Q_DECLARE_LOGGING_CATEGORY(lcUi)

// 安装异步文件日志。path 为空则只输出到 stderr（开发用）。
// 返回 false 表示文件打不开，此时退化为 stderr 输出。
bool installLogging(const QString &logFilePath = {}, int maxBytes = 8 * 1024 * 1024);

// 优雅退出时调用：flush 队列并关闭文件
void shutdownLogging();

} // namespace ip
