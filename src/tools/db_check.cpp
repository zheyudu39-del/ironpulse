// ip_dbcheck —— W1 验收工具
//
// 用法：
//   ip_dbcheck              连库 + 跑迁移 + 打印 schema 摘要
//   ip_dbcheck --dry-run    只连库，不迁移
//   ip_dbcheck --bench      做一次 COPY 写入吞吐基准（W3 会扩展）
//
// 存在意义：在没有任何界面的情况下证明"数据链路是通的"，
// 也让 CI 可以在无 GUI 环境下验证迁移。

#include "core/dbconfig.h"
#include "core/logging.h"
#include "data/migration_runner.h"
#include "data/pg_connection.h"
#include "data/pg_pool.h"
#include "data/pg_result.h"
#include "data/resources.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>

#include <cstdio>

using namespace ip;

namespace {

int printSchemaSummary(PgConnection &conn)
{
    auto ver = MigrationRunner::currentVersion(conn);
    if (!ver) {
        std::printf("  schema version: <error> %s\n", qPrintable(ver.error().message));
        return 1;
    }
    std::printf("  schema version : %d\n", ver.value());

    // 各 schema 下的表数量
    auto r = conn.exec(QStringLiteral(
        "SELECT table_schema, count(*)::text "
        "FROM information_schema.tables "
        "WHERE table_schema IN ('app','ref','ts','audit') AND table_type='BASE TABLE' "
        "GROUP BY table_schema ORDER BY table_schema"));
    if (r) {
        std::printf("  tables         : ");
        for (int i = 0; i < r.value().rowCount(); ++i) {
            std::printf("%s=%s ", qPrintable(r.value().text(i, 0)),
                                  qPrintable(r.value().text(i, 1)));
        }
        std::printf("\n");
    }

    // 分区列表
    auto parts = conn.exec(QStringLiteral(
        "SELECT inhrelid::regclass::text FROM pg_inherits "
        "WHERE inhparent = 'ts.sample'::regclass ORDER BY 1"));
    if (parts) {
        std::printf("  partitions     : ");
        for (int i = 0; i < parts.value().rowCount(); ++i)
            std::printf("%s ", qPrintable(parts.value().text(i, 0)));
        std::printf("\n");
    }

    // 种子数据
    auto counts = conn.exec(QStringLiteral(
        "SELECT (SELECT count(*) FROM ref.device)::text, "
        "       (SELECT count(*) FROM ref.tag)::text, "
        "       (SELECT count(*) FROM ts.sample)::text"));
    if (counts && counts.value().rowCount() > 0) {
        std::printf("  seed data      : devices=%s tags=%s samples=%s\n",
                    qPrintable(counts.value().text(0, 0)),
                    qPrintable(counts.value().text(0, 1)),
                    qPrintable(counts.value().text(0, 2)));
    }

    return 0;
}

// W1 先用多值 INSERT 验证写入路径；W3 会换成真正的 COPY 协议实现。
// 提前说明：面试时这正是"先把链路跑通，再做性能优化"的诚实叙事。
int runBench(PgConnection &conn, int rows)
{
    std::printf("\n[bench] inserting %d samples...\n", rows);

    QElapsedTimer timer;
    timer.start();

    const QDateTime base = QDateTime::currentDateTimeUtc();
    const int batch = 500;
    int inserted = 0;

    PgConnection::Transaction tx(conn);
    const Status beginSt = tx.begin();
    if (!beginSt) {
        std::printf("  BEGIN failed: %s\n", qPrintable(beginSt.error().message));
        return 1;
    }

    while (inserted < rows) {
        const int n = std::min(batch, rows - inserted);
        QStringList values;
        values.reserve(n);
        QVector<QVariant> params;
        params.reserve(n * 4);
        for (int i = 0; i < n; ++i) {
            const int p = params.size();
            values.append(QStringLiteral("($%1, $%2, $%3, $%4)")
                              .arg(p + 1).arg(p + 2).arg(p + 3).arg(p + 4));
            params.append(1);                                        // tag_id
            params.append(base.addSecs(-(inserted + i)));            // ts
            params.append(20.0 + (inserted + i) % 100);              // value
            params.append(0);                                        // quality
        }
        auto r = conn.exec(QStringLiteral("INSERT INTO ts.sample(tag_id, ts, value, quality) VALUES ")
                               + values.join(QLatin1Char(',')),
                           params);
        if (!r) {
            tx.rollback();
            std::printf("  insert failed [%s]: %s\n",
                        qPrintable(r.error().sqlState), qPrintable(r.error().message));
            return 1;
        }
        inserted += n;
    }

    auto commit = tx.commit();
    if (!commit) {
        std::printf("  COMMIT failed: %s\n", qPrintable(commit.error().message));
        return 1;
    }

    const qint64 ms = timer.elapsed();
    const double rps = ms > 0 ? (inserted * 1000.0 / ms) : 0.0;
    std::printf("  inserted %d rows in %lld ms  =>  %.0f rows/s\n", inserted, ms, rps);
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("ip_dbcheck"));
    app.setApplicationVersion(QStringLiteral("0.1.0"));

    // 静态库资源必须显式初始化，否则 qrc:/migrations 是空的
    ip_init_data_resources();

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("IronPulse 数据库连接与迁移验证工具"));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption dryRun(QStringLiteral("dry-run"), QStringLiteral("只连接，不执行迁移"));
    QCommandLineOption bench(QStringLiteral("bench"), QStringLiteral("写入吞吐基准"));
    QCommandLineOption benchRows(QStringLiteral("rows"), QStringLiteral("基准写入行数"),
                                 QStringLiteral("n"), QStringLiteral("10000"));
    QCommandLineOption verbose(QStringLiteral("verbose"), QStringLiteral("输出 DEBUG 日志"));
    parser.addOptions({dryRun, bench, benchRows, verbose});
    parser.process(app);

    if (parser.isSet(verbose))
        QLoggingCategory::setFilterRules(QStringLiteral("ip.*.debug=true"));

    installLogging();

    const DbConfig cfg = DbConfig::load();
    std::printf("IronPulse db check\n");
    std::printf("  target         : %s\n", qPrintable(cfg.describe()));
    std::printf("  Qt             : %s\n", qVersion());

    PgConnection conn;
    QElapsedTimer connectTimer;
    connectTimer.start();
    const Status st = conn.open(cfg.conninfo());
    if (!st) {
        std::printf("  CONNECT FAILED [%s]: %s\n",
                    errorCodeName(st.error().code), qPrintable(st.error().message));
        std::printf("\n检查：1) PostgreSQL 服务是否运行  "
                    "2) config.ini / IP_DB_* 环境变量是否正确  "
                    "3) 数据库 %s 是否已创建\n", qPrintable(cfg.dbname));
        return 2;
    }
    std::printf("  connected in   : %lld ms (backend pid %s)\n",
                connectTimer.elapsed(), qPrintable(conn.backendPid()));

    // 库不存在时给出明确指引（libpq 只会报 "database does not exist"）
    if (parser.isSet(dryRun)) {
        std::printf("  --dry-run: skip migrations\n");
        return printSchemaSummary(conn);
    }

    const auto migrations = MigrationRunner::loadEmbedded();
    std::printf("  migrations     : %lld embedded\n", static_cast<long long>(migrations.size()));
    if (migrations.isEmpty()) {
        std::printf("  ERROR: no migrations found in qrc:/migrations\n");
        return 3;
    }

    QElapsedTimer migTimer;
    migTimer.start();
    auto applied = MigrationRunner::apply(conn, migrations);
    if (!applied) {
        std::printf("  MIGRATION FAILED [%s]: %s\n",
                    errorCodeName(applied.error().code), qPrintable(applied.error().message));
        if (!applied.error().sqlState.isEmpty())
            std::printf("  sqlstate       : %s\n", qPrintable(applied.error().sqlState));
        return 4;
    }
    std::printf("  applied        : %d migration(s) in %lld ms\n",
                applied.value(), migTimer.elapsed());

    int rc = printSchemaSummary(conn);

    if (parser.isSet(bench)) {
        bool ok = false;
        const int rows = parser.value(benchRows).toInt(&ok);
        rc |= runBench(conn, ok && rows > 0 ? rows : 10000);
    }

    conn.close();
    shutdownLogging();
    std::printf("\nOK\n");
    return rc;
}
