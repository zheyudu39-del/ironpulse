#pragma once

// MigrationRunner —— 顺序、幂等、并发安全的 schema 迁移
//
// 三条原则（面试可讲）：
//   1. 幂等：每个迁移只应用一次，靠 app.schema_version 表记录
//   2. 顺序：按版本号严格递增，不允许跳号
//   3. 并发安全：启动时先拿 advisory lock，多客户端同时启动也只有一个在迁移
//      （工业现场经常是几台机器同时开机连同一个库）
//
// 迁移脚本内嵌在 qrc 里，保证 exe 自带 schema，不需要额外分发 .sql 文件。

#include "core/result.h"

#include <QString>
#include <QVector>

namespace ip {

class PgConnection;

struct Migration {
    int version = 0;
    QString name;
    QString sql;
};

class MigrationRunner
{
public:
    // 从 qrc:/migrations/*.sql 加载，文件名格式：0001_init.sql
    static QVector<Migration> loadEmbedded();

    // 把迁移应用到连接。返回应用的版本数（0 表示已是最新）。
    static Result<int> apply(PgConnection &conn, const QVector<Migration> &migrations);

    // 当前 schema 版本（无表时返回 0）
    static Result<int> currentVersion(PgConnection &conn);
};

} // namespace ip
