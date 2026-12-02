#pragma once

// Result<T, AppError> —— 不用异常的错误传播
//
// 为什么不用异常（面试可讲）：
//   1. Qt 的信号槽/事件循环不保证栈展开，异常穿过 Qt 边界是 UB 风险。
//   2. 工业客户端需要把"失败"当成正常控制流：连接断开、超时、约束冲突都是预期内的事，
//      用返回值表达比 try/catch 更贴合状态机。
//   3. 强制调用方处理错误，编译器帮你检查，比 "返回值 -1 表示失败" 可靠。
//
// 与 C++23 std::expected 同构，将来可一行替换。

#include <QString>
#include <optional>
#include <utility>

namespace ip {

enum class ErrorCode {
    Ok = 0,
    NotFound,      // 记录不存在
    Conflict,      // 唯一约束 / 乐观锁冲突
    Invalid,       // 参数非法
    Forbidden,     // 权限不足
    Timeout,       // 超时
    Unavailable,   // 连不上（可重试）
    Transient,     // 可重试的数据库错误（40001 序列化失败 / 40P01 死锁）
    Internal,      // 未预期的内部错误
};

inline const char *errorCodeName(ErrorCode c) noexcept
{
    switch (c) {
    case ErrorCode::Ok:          return "Ok";
    case ErrorCode::NotFound:    return "NotFound";
    case ErrorCode::Conflict:    return "Conflict";
    case ErrorCode::Invalid:     return "Invalid";
    case ErrorCode::Forbidden:   return "Forbidden";
    case ErrorCode::Timeout:     return "Timeout";
    case ErrorCode::Unavailable: return "Unavailable";
    case ErrorCode::Transient:   return "Transient";
    case ErrorCode::Internal:    return "Internal";
    }
    return "Unknown";
}

// 错误三件套：机器码 + 上下文（给日志）+ 用户可读文案（给界面）
// 默认 code 必须是 Ok：Result 成功时 error() 返回一个默认构造的 AppError，
// 若默认值是 Internal，调用方读 code() 会误判为失败。
struct AppError {
    ErrorCode code = ErrorCode::Ok;
    QString context;   // "PgConnection::exec" —— 给日志定位
    QString message;   // "连接超时（5s）" —— 给用户看
    QString sqlState;  // 数据库 SQLSTATE，非数据库错误时为空

    bool retryable() const noexcept
    {
        return code == ErrorCode::Transient || code == ErrorCode::Timeout
            || code == ErrorCode::Unavailable;
    }
};

template <typename T>
class Result
{
public:
    // 成功构造
    static Result ok(T value) { return Result(std::move(value)); }
    static Result fail(AppError e) { return Result(std::move(e)); }

    Result(T value) : m_value(std::move(value)) {}          // NOLINT 隐式构造，方便 return
    Result(AppError e) : m_error(std::move(e)) {}           // NOLINT

    bool isOk() const noexcept { return m_value.has_value(); }
    explicit operator bool() const noexcept { return isOk(); }

    // 只在确认 ok 时调用；否则是程序错误，直接断言
    const T &value() const & { Q_ASSERT_X(m_value.has_value(), "Result", "value() on error"); return *m_value; }
    T &value() & { Q_ASSERT_X(m_value.has_value(), "Result", "value() on error"); return *m_value; }
    T take() { Q_ASSERT_X(m_value.has_value(), "Result", "take() on error"); return std::move(*m_value); }

    // 成功时返回一个空错误对象，而不是解引用空 optional。
    // 这一点很关键：QVERIFY2(cond, qPrintable(r.error().message)) 在 cond 为真时
    // 也会求值 description（Qt 宏的行为），若 error() 对成功结果解引用空 optional，
    // 就是 UB —— MSVC 会直接 __fastfail (0xC0000409)。
    const AppError &error() const
    {
        static const AppError kNoError{};
        return m_error ? *m_error : kNoError;
    }
    ErrorCode code() const noexcept { return m_error ? m_error->code : ErrorCode::Ok; }

    // 值或默认值
    T valueOr(T fallback) const { return m_value ? *m_value : std::move(fallback); }

private:
    std::optional<T> m_value;
    std::optional<AppError> m_error;
};

// void 特化：只有成功/失败
template <>
class Result<void>
{
public:
    static Result ok() { return Result(); }
    static Result fail(AppError e) { return Result(std::move(e)); }

    Result() = default;
    Result(AppError e) : m_error(std::move(e)) {}   // NOLINT

    bool isOk() const noexcept { return !m_error.has_value(); }
    explicit operator bool() const noexcept { return isOk(); }

    // 同上：成功时返回空错误对象，避免空 optional 解引用
    const AppError &error() const
    {
        static const AppError kNoError{};
        return m_error ? *m_error : kNoError;
    }
    ErrorCode code() const noexcept { return m_error ? m_error->code : ErrorCode::Ok; }

private:
    std::optional<AppError> m_error;
};

using Status = Result<void>;

// 便捷构造
template <typename T>
inline Result<T> makeError(ErrorCode c, const QString &context, const QString &message,
                           const QString &sqlState = {})
{
    return Result<T>::fail(AppError{c, context, message, sqlState});
}

inline Status makeStatus(ErrorCode c, const QString &context, const QString &message,
                         const QString &sqlState = {})
{
    return Status::fail(AppError{c, context, message, sqlState});
}

} // namespace ip
