#include "data/pg_result.h"

#include <QDateTime>

#include <libpq-fe.h>

namespace ip {

PgResult::PgResult(pg_result *raw)
    : m_raw(raw)
{
}

PgResult::~PgResult()
{
    reset();
}

PgResult::PgResult(PgResult &&other) noexcept
    : m_raw(other.m_raw)
{
    other.m_raw = nullptr;
}

PgResult &PgResult::operator=(PgResult &&other) noexcept
{
    if (this != &other) {
        reset();
        m_raw = other.m_raw;
        other.m_raw = nullptr;
    }
    return *this;
}

void PgResult::reset() noexcept
{
    if (m_raw) {
        PQclear(m_raw);
        m_raw = nullptr;
    }
}

bool PgResult::isOk() const
{
    if (!m_raw)
        return false;
    const ExecStatusType st = PQresultStatus(m_raw);
    return st == PGRES_TUPLES_OK || st == PGRES_COMMAND_OK || st == PGRES_SINGLE_TUPLE;
}

QString PgResult::sqlState() const
{
    if (!m_raw)
        return {};
    return QString::fromLatin1(PQresultErrorField(m_raw, PG_DIAG_SQLSTATE));
}

QString PgResult::errorMessage() const
{
    if (!m_raw)
        return QStringLiteral("null result");
    return QString::fromUtf8(PQresultErrorMessage(m_raw)).trimmed();
}

int PgResult::rowCount() const
{
    return m_raw ? PQntuples(m_raw) : 0;
}

int PgResult::columnCount() const
{
    return m_raw ? PQnfields(m_raw) : 0;
}

QString PgResult::columnName(int col) const
{
    if (!m_raw || col < 0 || col >= PQnfields(m_raw))
        return {};
    return QString::fromUtf8(PQfname(m_raw, col));
}

int PgResult::columnIndex(const QString &name) const
{
    if (!m_raw)
        return -1;
    const QByteArray utf8 = name.toUtf8();
    return PQfnumber(m_raw, utf8.constData());
}

bool PgResult::isNull(int row, int col) const
{
    if (!m_raw || row < 0 || row >= PQntuples(m_raw))
        return true;
    return PQgetisnull(m_raw, row, col) != 0;
}

QString PgResult::text(int row, int col) const
{
    if (isNull(row, col))
        return {};
    return QString::fromUtf8(PQgetvalue(m_raw, row, col));
}

qint64 PgResult::toLongLong(int row, int col) const
{
    if (isNull(row, col))
        return 0;
    return QByteArray(PQgetvalue(m_raw, row, col)).toLongLong();
}

int PgResult::toInt(int row, int col) const
{
    return static_cast<int>(toLongLong(row, col));
}

double PgResult::toDouble(int row, int col) const
{
    if (isNull(row, col))
        return 0.0;
    return QByteArray(PQgetvalue(m_raw, row, col)).toDouble();
}

bool PgResult::toBool(int row, int col) const
{
    if (isNull(row, col))
        return false;
    const QByteArray v = QByteArray(PQgetvalue(m_raw, row, col));
    return v == "t" || v == "true" || v == "1";
}

QDateTime PgResult::toDateTime(int row, int col) const
{
    if (isNull(row, col))
        return {};
    // PostgreSQL 的 timestamptz 文本形如 "2026-11-26 01:23:45.678+08"
    return QDateTime::fromString(text(row, col), Qt::ISODateWithMs);
}

qint64 PgResult::affectedRows() const
{
    if (!m_raw)
        return -1;
    const char *tuples = PQcmdTuples(m_raw);
    if (!tuples || *tuples == '\0')
        return 0;
    return QByteArray(tuples).toLongLong();
}

QVector<QVariantMap> PgResult::toMaps() const
{
    QVector<QVariantMap> out;
    if (!m_raw)
        return out;

    const int rows = PQntuples(m_raw);
    const int cols = PQnfields(m_raw);
    out.reserve(rows);
    for (int r = 0; r < rows; ++r) {
        QVariantMap map;
        for (int c = 0; c < cols; ++c) {
            const QString key = QString::fromUtf8(PQfname(m_raw, c));
            map.insert(key, isNull(r, c) ? QVariant() : QVariant(text(r, c)));
        }
        out.append(map);
    }
    return out;
}

ErrorCode errorCodeFromSqlState(const QString &sqlState)
{
    // 参考 PostgreSQL 附录 A 的 SQLSTATE 分类
    //   Class 23 — Integrity Constraint Violation
    //   Class 40 — Transaction Rollback（可重试）
    //   Class 08 — Connection Exception
    //   Class 57 — Operator Intervention（含 57014 query_canceled）
    if (sqlState.startsWith(QStringLiteral("23505")))
        return ErrorCode::Conflict;          // unique_violation
    if (sqlState.startsWith(QStringLiteral("23503")))
        return ErrorCode::Conflict;          // foreign_key_violation
    if (sqlState.startsWith(QStringLiteral("23514")))
        return ErrorCode::Invalid;           // check_violation
    if (sqlState.startsWith(QStringLiteral("23502")))
        return ErrorCode::Invalid;           // not_null_violation
    if (sqlState.startsWith(QStringLiteral("40001")))
        return ErrorCode::Transient;         // serialization_failure
    if (sqlState.startsWith(QStringLiteral("40P01")))
        return ErrorCode::Transient;         // deadlock_detected
    if (sqlState.startsWith(QStringLiteral("57014")))
        return ErrorCode::Timeout;           // query_canceled（statement_timeout）
    if (sqlState.startsWith(QStringLiteral("08")))
        return ErrorCode::Unavailable;       // connection_exception
    if (sqlState.startsWith(QStringLiteral("22")))
        return ErrorCode::Invalid;           // data_exception
    if (sqlState.startsWith(QStringLiteral("42")))
        return ErrorCode::Internal;          // syntax_error_or_access_rule_violation
    return ErrorCode::Internal;
}

AppError errorFromResult(const PgResult &res, const QString &context)
{
    const QString state = res.sqlState();
    return AppError{
        errorCodeFromSqlState(state),
        context,
        res.errorMessage(),
        state,
    };
}

} // namespace ip
