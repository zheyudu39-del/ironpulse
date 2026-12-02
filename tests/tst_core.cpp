// tst_core —— 纯逻辑测试，不碰数据库，CI 里必定能跑
//
// 覆盖：
//   * Result<T> 的成功/失败路径与 valueOr
//   * 强类型 ID 的比较
//   * SQLSTATE → ErrorCode 的映射（重试策略依赖它，必须准确）
//   * DbConfig 的连接串转义（密码含单引号时不能拼坏）

#include "core/dbconfig.h"
#include "core/domain.h"
#include "core/result.h"
#include "data/pg_result.h"

#include <QtTest>

using namespace ip;

class TestCore : public QObject
{
    Q_OBJECT

private slots:
    // ---- Result --------------------------------------------------------------
    void resultOk();
    void resultFail();
    void resultVoid();
    void resultValueOr();
    void errorOnSuccessIsSafe();

    // ---- 领域类型 ------------------------------------------------------------
    void strongIdEquality();
    void qualityAndStateNames();

    // ---- SQLSTATE 映射 -------------------------------------------------------
    void sqlStateMapping_data();
    void sqlStateMapping();

    // ---- 连接串 --------------------------------------------------------------
    void conninfoEscapesPassword();
    void conninfoDescribeHidesPassword();
};

void TestCore::resultOk()
{
    auto r = Result<int>::ok(42);
    QVERIFY(r.isOk());
    QVERIFY(static_cast<bool>(r));
    QCOMPARE(r.value(), 42);
    QCOMPARE(static_cast<int>(r.code()), static_cast<int>(ErrorCode::Ok));
}

void TestCore::resultFail()
{
    auto r = makeError<int>(ErrorCode::Conflict, "ctx", "dup key", "23505");
    QVERIFY(!r.isOk());
    QVERIFY(!static_cast<bool>(r));
    QCOMPARE(static_cast<int>(r.error().code), static_cast<int>(ErrorCode::Conflict));
    QCOMPARE(r.error().sqlState, QStringLiteral("23505"));
    QVERIFY(!r.error().retryable());
}

void TestCore::resultVoid()
{
    QVERIFY(Status::ok().isOk());

    auto bad = makeStatus(ErrorCode::Timeout, "ctx", "timed out");
    QVERIFY(!bad.isOk());
    QVERIFY(bad.error().retryable());   // Timeout 必须标记为可重试
}

void TestCore::resultValueOr()
{
    QCOMPARE(Result<int>::ok(7).valueOr(0), 7);
    QCOMPARE(makeError<int>(ErrorCode::NotFound, "c", "m").valueOr(99), 99);
}

// 回归测试：QVERIFY2(cond, qPrintable(r.error().message)) 在 cond 为真时
// 仍会求值 description。error() 若对成功结果解引用空 optional，就是 UB
// （MSVC 实测 __fastfail 0xC0000409）。所以成功时必须返回安全的空错误对象。
void TestCore::errorOnSuccessIsSafe()
{
    auto ok = Result<int>::ok(1);
    QVERIFY2(ok.isOk(), qPrintable(ok.error().message));      // 这里必须不崩
    // 注意：ErrorCode 是普通 enum class，没有 Q_ENUM，QCOMPARE 无法格式化，
    // 这里显式比较整型值
    QCOMPARE(static_cast<int>(ok.error().code), static_cast<int>(ErrorCode::Ok));
    QVERIFY(ok.error().message.isEmpty());

    Status okStatus = Status::ok();
    QVERIFY2(okStatus.isOk(), qPrintable(okStatus.error().message));
    QCOMPARE(static_cast<int>(okStatus.error().code), static_cast<int>(ErrorCode::Ok));

    // 失败路径仍然要给出真实错误
    auto bad = makeError<int>(ErrorCode::Conflict, "ctx", "dup");
    QVERIFY2(!bad.isOk(), qPrintable(bad.error().message));
    QCOMPARE(bad.error().message, QStringLiteral("dup"));
}

void TestCore::strongIdEquality()
{
    DeviceId a{1}, b{1}, c{2};
    QVERIFY(a == b);
    QVERIFY(a != c);
    QVERIFY(a < c);
    QVERIFY(a.isValid());
    QVERIFY(!DeviceId{0}.isValid());
    QVERIFY(!DeviceId{-1}.isValid());
}

void TestCore::qualityAndStateNames()
{
    QCOMPARE(QString::fromLatin1(qualityName(Quality::Good)), QStringLiteral("good"));
    QCOMPARE(QString::fromLatin1(alarmStateName(AlarmState::Acked)), QStringLiteral("acked"));
    QCOMPARE(QString::fromLatin1(connStateName(ConnState::Reconnecting)),
             QStringLiteral("reconnecting"));
}

void TestCore::sqlStateMapping_data()
{
    QTest::addColumn<QString>("sqlState");
    QTest::addColumn<int>("expected");   // ErrorCode 的整数值

    QTest::newRow("unique violation")   << "23505" << int(ErrorCode::Conflict);
    QTest::newRow("foreign key")        << "23503" << int(ErrorCode::Conflict);
    QTest::newRow("check violation")    << "23514" << int(ErrorCode::Invalid);
    QTest::newRow("serialization")      << "40001" << int(ErrorCode::Transient);
    QTest::newRow("deadlock")           << "40P01" << int(ErrorCode::Transient);
    QTest::newRow("query canceled")     << "57014" << int(ErrorCode::Timeout);
    QTest::newRow("connection failure") << "08006" << int(ErrorCode::Unavailable);
    QTest::newRow("syntax error")       << "42601" << int(ErrorCode::Internal);
    QTest::newRow("data exception")     << "22003" << int(ErrorCode::Invalid);
    QTest::newRow("unknown")            << "XX000" << int(ErrorCode::Internal);
}

void TestCore::sqlStateMapping()
{
    QFETCH(QString, sqlState);
    QFETCH(int, expected);
    QCOMPARE(int(errorCodeFromSqlState(sqlState)), expected);
}

void TestCore::conninfoEscapesPassword()
{
    DbConfig cfg;
    cfg.password = QStringLiteral("pa'ss\\word");
    const QString info = cfg.conninfo();

    // 单引号与反斜杠必须被转义，否则 libpq 会把密码截断
    QVERIFY(info.contains(QStringLiteral("password='pa\\'ss\\\\word'")));
    QVERIFY(info.contains(QStringLiteral("host='127.0.0.1'")));
    QVERIFY(info.contains(QStringLiteral("port=5432")));
}

void TestCore::conninfoDescribeHidesPassword()
{
    DbConfig cfg;
    cfg.user = QStringLiteral("alice");
    cfg.password = QStringLiteral("secret");
    const QString desc = cfg.describe();

    QVERIFY(desc.contains(QStringLiteral("alice")));
    QVERIFY(!desc.contains(QStringLiteral("secret")));
}

QTEST_MAIN(TestCore)
#include "tst_core.moc"
