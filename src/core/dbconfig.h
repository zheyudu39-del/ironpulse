#pragma once

// 数据库连接配置
//
// 加载优先级（高 → 低）：
//   1. 环境变量 IP_DB_*（CI 与临时调试用）
//   2. config.ini（用户机器上的实际配置）
//   3. 内置默认值
//
// 密码不落明文到仓库：config.ini 已在 .gitignore 里，仓库只提交 .example。

#include <QString>

namespace ip {

struct DbConfig {
    QString host = QStringLiteral("127.0.0.1");
    int port = 5432;
    QString dbname = QStringLiteral("ironpulse");
    QString user = QStringLiteral("postgres");
    QString password;
    int connectTimeoutSec = 5;
    int poolSize = 4;                 // 每线程独占一条连接
    QString applicationName = QStringLiteral("ironpulse");

    // 拼成 libpq 连接串。密码单独传，避免出现在日志里。
    QString conninfo() const;
    // 用于日志/界面显示的脱敏描述
    QString describe() const;

    // 从 config.ini + 环境变量合并加载。path 为空则用默认查找路径。
    static DbConfig load(const QString &iniPath = {});
    // 写回 config.ini（设置页用），失败返回 false
    bool save(const QString &iniPath) const;
};

} // namespace ip
