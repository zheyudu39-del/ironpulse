#include "data/migration_runner.h"
#include "data/pg_connection.h"
#include "data/pg_result.h"

#include "core/logging.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>

namespace ip {

namespace {

// 迁移必须在一个事务里完成，且期间持有 advisory lock。
// 用 hashtext 把字符串常量变成 int8，避免魔法数字散落。
constexpr const char *kLockKey = "ironpulse_schema_migration";

struct AdvisoryLockGuard {
    PgConnection &conn;
    bool held = false;

    explicit AdvisoryLockGuard(PgConnection &c) : conn(c) {}

    Status acquire()
    {
        auto r = conn.exec(QStringLiteral("SELECT pg_advisory_lock(hashtext($1))"),
                           {QString::fromLatin1(kLockKey)});
        if (!r)
            return makeStatus(r.error().code, QStringLiteral("MigrationRunner::lock"),
                              r.error().message, r.error().sqlState);
        held = true;
        return Status::ok();
    }

    ~AdvisoryLockGuard()
    {
        if (held) {
            conn.exec(QStringLiteral("SELECT pg_advisory_unlock(hashtext($1))"),
                      {QString::fromLatin1(kLockKey)});
        }
    }
};

} // namespace

QVector<Migration> MigrationRunner::loadEmbedded()
{
    QVector<Migration> out;

    QDir dir(QStringLiteral(":/migrations"));
    const QStringList files = dir.entryList({QStringLiteral("*.sql")}, QDir::Files, QDir::Name);

    static const QRegularExpression re(QStringLiteral("^(\\d{4})_(.+)\\.sql$"));

    for (const QString &fileName : files) {
        const auto m = re.match(fileName);
        if (!m.hasMatch()) {
            qCWarning(lcData) << "skipping migration with unexpected name:" << fileName;
            continue;
        }

        QFile f(dir.filePath(fileName));
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            qCWarning(lcData) << "cannot open migration" << fileName << ":" << f.errorString();
            continue;
        }

        Migration mig;
        mig.version = m.captured(1).toInt();
        mig.name = m.captured(2);
        mig.sql = QString::fromUtf8(f.readAll());
        out.append(mig);
    }

    std::sort(out.begin(), out.end(), [](const Migration &a, const Migration &b) {
        return a.version < b.version;
    });
    return out;
}

Result<int> MigrationRunner::currentVersion(PgConnection &conn)
{
    // 坑：不能写成
    //   SELECT COALESCE((SELECT MAX(version) FROM app.schema_version), 0)
    //   WHERE to_regclass('app.schema_version') IS NOT NULL
    // PostgreSQL 在解析阶段就会解析子查询里的表名，to_regclass 兜不住，
    // 表不存在时直接报 42P01。正确做法是先查 catalog 判断存在性。
    auto exists = conn.exec(QStringLiteral(
        "SELECT count(*) FROM pg_class c "
        "JOIN pg_namespace n ON n.oid = c.relnamespace "
        "WHERE n.nspname = 'app' AND c.relname = 'schema_version' "
        "AND c.relkind = 'r'"));
    if (!exists)
        return Result<int>::fail(exists.error());

    if (exists.value().toInt(0, 0) == 0)
        return Result<int>::ok(0);      // 迁移表还不存在

    auto r = conn.exec(QStringLiteral("SELECT COALESCE(MAX(version), 0) FROM app.schema_version"));
    if (!r)
        return Result<int>::fail(r.error());
    return Result<int>::ok(r.value().toInt(0, 0));
}

Result<int> MigrationRunner::apply(PgConnection &conn, const QVector<Migration> &migrations)
{
    if (migrations.isEmpty())
        return Result<int>::ok(0);

    // 1. 拿 advisory lock（session 级，事务外）
    AdvisoryLockGuard lock(conn);
    {
        const Status st = lock.acquire();
        if (!st)
            return Result<int>::fail(st.error());
    }

    // 2. 读当前版本
    auto cur = currentVersion(conn);
    if (!cur)
        return Result<int>::fail(cur.error());
    const int fromVersion = cur.value();

    int applied = 0;
    for (const Migration &mig : migrations) {
        if (mig.version <= fromVersion)
            continue;

        qCInfo(lcData) << "applying migration" << mig.version << mig.name;

        // 每个迁移单独一个事务：失败只回滚这一个，前面的保留
        PgConnection::Transaction tx(conn);
        Status st = tx.begin();
        if (!st)
            return Result<int>::fail(st.error());

        // 迁移脚本是多条 DDL，必须走简单协议（execScript）
        const Status scriptSt = conn.execScript(mig.sql);
        if (!scriptSt) {
            tx.rollback();
            return makeError<int>(scriptSt.error().code,
                                  QStringLiteral("MigrationRunner::apply v%1 (%2)")
                                      .arg(mig.version).arg(mig.name),
                                  scriptSt.error().message, scriptSt.error().sqlState);
        }

        // 记录版本
        auto rec = conn.exec(
            QStringLiteral("INSERT INTO app.schema_version(version, name) VALUES ($1, $2)"),
            {mig.version, mig.name});
        if (!rec) {
            tx.rollback();
            return makeError<int>(rec.error().code, QStringLiteral("MigrationRunner::record"),
                                  rec.error().message, rec.error().sqlState);
        }

        st = tx.commit();
        if (!st)
            return Result<int>::fail(st.error());

        ++applied;
    }

    qCInfo(lcData) << "migrations done, applied" << applied << "version(s)";
    return Result<int>::ok(applied);
}

} // namespace ip
