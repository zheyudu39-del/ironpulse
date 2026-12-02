#include "data/pg_connection.h"
#include "data/pg_result.h"

#include "core/logging.h"

#include <QDateTime>
#include <QThread>

#include <libpq-fe.h>

namespace ip {

PgConnection::~PgConnection()
{
    close();
}

Status PgConnection::open(const QString &conninfo)
{
    close();

    m_conn = PQconnectdb(conninfo.toUtf8().constData());
    if (!m_conn)
        return makeStatus(ErrorCode::Internal, QStringLiteral("PgConnection::open"),
                          QStringLiteral("PQconnectdb 返回空句柄（内存不足）"));

    if (PQstatus(m_conn) != CONNECTION_OK) {
        const QString msg = QString::fromUtf8(PQerrorMessage(m_conn)).trimmed();
        PQfinish(m_conn);
        m_conn = nullptr;
        return makeStatus(ErrorCode::Unavailable, QStringLiteral("PgConnection::open"), msg);
    }
    //数据库连接

    // 统一时区，避免 timestamptz 在不同机器上显示不一致
    PQexec(m_conn, "SET TIME ZONE 'UTC'");

    m_ownerThread = reinterpret_cast<quintptr>(QThread::currentThreadId());
    qCInfo(lcData) << "connected, backend pid =" << backendPid();
    return Status::ok();
}

void PgConnection::close()
{
    if (m_conn) {
        PQfinish(m_conn);
        m_conn = nullptr;
    }
    m_inTransaction = false;
}

bool PgConnection::isOpen() const noexcept
{
    return m_conn && PQstatus(m_conn) == CONNECTION_OK;
}

bool PgConnection::ping()
{
    if (!isOpen())
        return false;
    PgResult r(PQexec(m_conn, "SELECT 1"));
    return r.isOk();
}

void PgConnection::assertOwnerThread(const char *what) const
{
#ifdef QT_DEBUG
    const auto current = reinterpret_cast<quintptr>(QThread::currentThreadId());
    if (m_ownerThread != 0 && current != m_ownerThread) {
        qCCritical(lcData) << "THREAD AFFINITY VIOLATION in" << what
                           << ": conn owned by thread" << m_ownerThread
                           << "used from thread" << current;
        Q_ASSERT_X(false, "PgConnection", "PGconn used from a different thread");
    }
#else
    Q_UNUSED(what)
#endif
}

void PgConnection::adoptCurrentThread() noexcept
{
    m_ownerThread = reinterpret_cast<quintptr>(QThread::currentThreadId());
}

Result<PgResult> PgConnection::exec(const QString &sql, const QVector<QVariant> &params)
{
    assertOwnerThread("exec");

    if (!m_conn) {
        return makeError<PgResult>(ErrorCode::Unavailable, QStringLiteral("PgConnection::exec"),
                                   QStringLiteral("连接未建立"));
    }

    const QByteArray sqlUtf8 = sql.toUtf8();

    // 全部按文本格式传参：简单、可读，且在数据量不大时性能足够。
    // 若将来需要二进制传输（如大量 double），再按列类型切换 paramFormats。
    QVector<QByteArray> paramStorage;
    paramStorage.reserve(params.size());
    QVector<const char *> paramValues;
    paramValues.reserve(params.size());

    for (const QVariant &p : params) {
        if (p.isNull() || !p.isValid()) {
            paramStorage.append(QByteArray());
            paramValues.append(nullptr);        // NULL
        } else if (p.userType() == QMetaType::QByteArray) {
            paramStorage.append(p.toByteArray());
            paramValues.append(paramStorage.last().constData());
        } else if (p.userType() == QMetaType::Bool) {
            paramStorage.append(p.toBool() ? QByteArray("t") : QByteArray("f"));
            paramValues.append(paramStorage.last().constData());
        } else if (p.userType() == QMetaType::QDateTime) {
            paramStorage.append(p.toDateTime().toUTC().toString(Qt::ISODateWithMs).toUtf8());
            paramValues.append(paramStorage.last().constData());
        } else if (p.userType() == QMetaType::Double) {
            paramStorage.append(QByteArray::number(p.toDouble(), 'g', 17));
            paramValues.append(paramStorage.last().constData());
        } else if (p.userType() == QMetaType::QString) {
            paramStorage.append(p.toString().toUtf8());
            paramValues.append(paramStorage.last().constData());
        } else {
            paramStorage.append(p.toString().toUtf8());
            paramValues.append(paramStorage.last().constData());
        }
    }

    PgResult result(PQexecParams(m_conn,
                                 sqlUtf8.constData(),
                                 params.size(),
                                 nullptr,             // 让服务器推断参数类型
                                 paramValues.isEmpty() ? nullptr : paramValues.constData(),
                                 nullptr,             // 全部文本格式
                                 nullptr,
                                 0));

    if (!result.isValid()) {
        m_lastError = QString::fromUtf8(PQerrorMessage(m_conn)).trimmed();
        return makeError<PgResult>(ErrorCode::Unavailable, QStringLiteral("PgConnection::exec"),
                                   m_lastError);
    }

    if (!result.isOk()) {
        m_lastError = result.errorMessage();
        qCWarning(lcData).noquote() << "query failed [" << result.sqlState() << "]"
                                    << m_lastError << "\n  SQL:" << sql;
        return Result<PgResult>::fail(errorFromResult(result, QStringLiteral("PgConnection::exec")));
    }

    return Result<PgResult>::ok(std::move(result));
}

Status PgConnection::execScript(const QString &script)
{
    assertOwnerThread("execScript");

    if (!m_conn)
        return makeStatus(ErrorCode::Unavailable, QStringLiteral("PgConnection::execScript"),
                          QStringLiteral("连接未建立"));

    // 简单查询协议：支持一次发送多条语句，由服务器按顺序执行。
    // 因为脚本来自内置 qrc，不存在注入风险；不要用这个接口处理用户输入。
    PgResult result(PQexec(m_conn, script.toUtf8().constData()));
    if (!result.isValid()) {
        m_lastError = QString::fromUtf8(PQerrorMessage(m_conn)).trimmed();
        return makeStatus(ErrorCode::Unavailable, QStringLiteral("PgConnection::execScript"),
                          m_lastError);
    }
    if (!result.isOk()) {
        m_lastError = result.errorMessage();
        qCWarning(lcData).noquote() << "script failed [" << result.sqlState() << "]"
                                    << m_lastError;
        const AppError err = errorFromResult(result, QStringLiteral("PgConnection::execScript"));
        return Status::fail(err);
    }
    return Status::ok();
}

// ---- CopyWriter -------------------------------------------------------------

PgConnection::CopyWriter::CopyWriter(PgConnection &conn, QString copySql)
    : m_conn(conn)
    , m_sql(std::move(copySql))
{
}

PgConnection::CopyWriter::~CopyWriter()
{
    // 析构时仍在 COPY 状态：必须中止，否则连接会卡住，后续查询全部失败
    if (m_active && !m_finished) {
        qCWarning(lcData) << "CopyWriter destroyed mid-copy, aborting";
        PQputCopyEnd(m_conn.m_conn, "CopyWriter destroyed before finish()");
        PgResult drain(PQgetResult(m_conn.m_conn));
        Q_UNUSED(drain)
    }
}

Status PgConnection::CopyWriter::begin()
{
    m_conn.assertOwnerThread("CopyWriter::begin");

    if (!m_conn.m_conn)
        return makeStatus(ErrorCode::Unavailable, QStringLiteral("CopyWriter::begin"),
                          QStringLiteral("连接未建立"));

    PgResult r(PQexec(m_conn.m_conn, m_sql.toUtf8().constData()));
    if (!r.isValid() || PQresultStatus(r.raw()) != PGRES_COPY_IN) {
        m_conn.m_lastError = r.isValid() ? r.errorMessage()
                                         : QString::fromUtf8(PQerrorMessage(m_conn.m_conn)).trimmed();
        qCWarning(lcData) << "COPY begin failed:" << m_conn.m_lastError;
        return makeStatus(r.isOk() ? ErrorCode::Internal : errorCodeFromSqlState(r.sqlState()),
                          QStringLiteral("CopyWriter::begin"), m_conn.m_lastError, r.sqlState());
    }

    m_active = true;
    return Status::ok();
}

Status PgConnection::CopyWriter::write(const QByteArray &chunk)
{
    if (!m_active)
        return makeStatus(ErrorCode::Internal, QStringLiteral("CopyWriter::write"),
                          QStringLiteral("COPY 未开始"));

    // PQputCopyData 返回 1 表示成功，0 表示忙（需要重试），-1 表示错误
    int rc = 0;
    do {
        rc = PQputCopyData(m_conn.m_conn, chunk.constData(), chunk.size());
    } while (rc == 0);

    if (rc < 0) {
        m_conn.m_lastError = QString::fromUtf8(PQerrorMessage(m_conn.m_conn)).trimmed();
        return makeStatus(ErrorCode::Unavailable, QStringLiteral("CopyWriter::write"),
                          m_conn.m_lastError);
    }
    return Status::ok();
}

Status PgConnection::CopyWriter::finish()
{
    if (!m_active || m_finished)
        return makeStatus(ErrorCode::Internal, QStringLiteral("CopyWriter::finish"),
                          QStringLiteral("COPY 状态不正确"));

    if (PQputCopyEnd(m_conn.m_conn, nullptr) < 0) {
        m_conn.m_lastError = QString::fromUtf8(PQerrorMessage(m_conn.m_conn)).trimmed();
        m_active = false;
        return makeStatus(ErrorCode::Unavailable, QStringLiteral("CopyWriter::finish"),
                          m_conn.m_lastError);
    }

    // COPY 的最终结果要读回来：错误（如约束冲突）在 PQputCopyEnd 之后才报告
    PgResult r(PQgetResult(m_conn.m_conn));
    m_active = false;
    m_finished = true;

    if (!r.isValid()) {
        m_conn.m_lastError = QString::fromUtf8(PQerrorMessage(m_conn.m_conn)).trimmed();
        return makeStatus(ErrorCode::Unavailable, QStringLiteral("CopyWriter::finish"),
                          m_conn.m_lastError);
    }
    if (!r.isOk()) {
        m_conn.m_lastError = r.errorMessage();
        qCWarning(lcData) << "COPY failed [" << r.sqlState() << "]" << m_conn.m_lastError;
        return Status::fail(errorFromResult(r, QStringLiteral("CopyWriter::finish")));
    }

    // 排空可能残留的结果（PQgetResult 返回 nullptr 表示结束）
    while (PQgetResult(m_conn.m_conn) != nullptr) {
        // 理论上 COPY 只返回一个结果，这里做防御性清理
    }

    return Status::ok();
}

std::unique_ptr<PgConnection::CopyWriter> PgConnection::beginCopy(const QString &copySql)
{
    return std::make_unique<CopyWriter>(*this, copySql);
}

Result<QVariantMap> PgConnection::queryOne(const QString &sql, const QVector<QVariant> &params)
{
    auto r = exec(sql, params);
    if (!r)
        return Result<QVariantMap>::fail(r.error());

    const PgResult &res = r.value();
    if (res.rowCount() == 0) {
        return makeError<QVariantMap>(ErrorCode::NotFound, QStringLiteral("PgConnection::queryOne"),
                                      QStringLiteral("查询未返回任何行"));
    }

    QVariantMap map;
    const int cols = res.columnCount();
    for (int c = 0; c < cols; ++c) {
        const QString key = res.columnName(c);
        map.insert(key, res.isNull(0, c) ? QVariant() : QVariant(res.text(0, c)));
    }
    return Result<QVariantMap>::ok(std::move(map));
}

QString PgConnection::backendPid() const
{
    if (!m_conn)
        return {};
    return QString::number(PQbackendPID(m_conn));
}

Status PgConnection::setSessionParam(const QString &name, const QString &value)
{
    // 用 set_config 走参数化，避免拼接
    auto r = exec(QStringLiteral("SELECT set_config($1, $2, false)"),
                  {name, value});
    if (!r)
        return makeStatus(r.error().code, QStringLiteral("PgConnection::setSessionParam"),
                          r.error().message, r.error().sqlState);
    return Status::ok();
}

// ---- Transaction ------------------------------------------------------------

PgConnection::Transaction::Transaction(PgConnection &conn)
    : m_conn(conn)
{
}

PgConnection::Transaction::~Transaction()
{
    // 析构时若还没 commit/rollback，自动回滚 —— 异常安全的关键
    if (m_active && !m_finished) {
        m_conn.exec(QStringLiteral("ROLLBACK"));
        qCWarning(lcData) << "transaction destroyed without commit, rolled back";
    }
}

Status PgConnection::Transaction::begin()
{
    auto r = m_conn.exec(QStringLiteral("BEGIN"));
    if (!r)
        return makeStatus(r.error().code, QStringLiteral("Transaction::begin"),
                          r.error().message, r.error().sqlState);
    m_active = true;
    m_finished = false;
    return Status::ok();
}

Status PgConnection::Transaction::commit()
{
    if (!m_active)
        return makeStatus(ErrorCode::Internal, QStringLiteral("Transaction::commit"),
                          QStringLiteral("事务未开始"));
    auto r = m_conn.exec(QStringLiteral("COMMIT"));
    m_active = false;
    m_finished = true;
    if (!r)
        return makeStatus(r.error().code, QStringLiteral("Transaction::commit"),
                          r.error().message, r.error().sqlState);
    return Status::ok();
}

Status PgConnection::Transaction::rollback()
{
    if (!m_active)
        return Status::ok();
    auto r = m_conn.exec(QStringLiteral("ROLLBACK"));
    m_active = false;
    m_finished = true;
    if (!r)
        return makeStatus(r.error().code, QStringLiteral("Transaction::rollback"),
                          r.error().message, r.error().sqlState);
    return Status::ok();
}

} // namespace ip
