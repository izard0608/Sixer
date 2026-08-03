#pragma once
/// @file Error.h
/// @brief 全项目统一的错误载体和业务返回值容器。
///
/// 核心设计：
/// - Error 按 DEVELOPMENT.md §9 错误码体系携带 code + message + data，
///   data 为 nlohmann::json，可嵌入扇区号/地址/期望值等结构化诊断信息供 AI 消费。
/// - Result\<T\> 是类 monad 业务返回值，替代异常作为控制流（编译层 -fno-exceptions）。
///   成功路径返回 T，失败路径返回 Error；通过 IsOk() 或 operator bool 判定。
/// - Err = Result\<std::monostate\> 用于无返回值的业务方法。
///
/// @note 禁止跨模块裸抛异常；异步回调内禁止抛异常（经 EventBus 中转）。
/// @note Value() / GetError() / TakeValue() 在未检查时触发 debug 断言（NDEBUG 下 UB）。

#include <cassert>
#include <string>
#include <utility>
#include <variant>

#include <nlohmann/json.hpp>

namespace sixer {
    /// @brief 项目级 JSON 类型别名，引入第三方 nlohmann::json 作为唯一结构化数据载体。
    using Json = nlohmann::json;

    // ========================================================================
    //  Error — 全项目唯一错误表示
    // ========================================================================

    /// @brief 结构化错误，全项目唯一错误表示。
    ///
    /// error::data 携带定位信息（扇区号/地址/期望值等），使 AI/CLI 客户端无需解析
    /// message 字符串即可完成诊断。
    struct Error {
        /// @brief 错误码，按 DEVELOPMENT.md §9 分区间，负值。
        int code = 0;
        /// @brief 人类可读的简短错误描述（英文）。
        std::string message;
        /// @brief 结构化诊断细节（扇区号/地址/期望值等），可为 null。
        Json data;

        Error() = default;
        /// @brief 从错误码、消息和可选 data 构造 Error。
        /// @param c 错误码（ErrorCodes.h 中的预定义常量）。
        /// @param m 简短描述。
        /// @param d 结构化诊断数据，默认为 null。
        Error(const int c, std::string m, Json d = {}) :
            code(c), message(std::move(m)), data(std::move(d)) {}

        /// @brief 序列化为 JSON-RPC 错误对象形态。
        /// @return {"code":..., "message":..., "data":...}，data 为 null 时省略。
        /// @note JSON 序列化只在 RPC 与日志边界发生，热路径禁止调用。
        [[nodiscard]] Json ToJson() const {
            Json j;
            j["code"] = code;
            j["message"] = message;
            if (!data.is_null())
                j["data"] = data;
            return j;
        }
    };

    // ========================================================================
    //  Result<T> — 业务返回值（类 monad）
    // ========================================================================

    /// @brief 业务操作的结果容器，替代异常作为错误处理机制。
    ///
    /// 每个 Result 实例处于"成功"或"失败"二态之一。成功时持有 T 类型值，失败时持有 Error。
    /// 读取前应先通过 IsOk() 或 operator bool 判定状态，否则触发 debug 断言。
    ///
    /// @tparam T 成功时持有的值类型，必须支持移动构造。
    template <typename T>
    class Result {
    public:
        /// @name 工厂方法
        /// @{

        /// @brief 构造成功的 Result，持有 \p value。
        static Result Ok(T value) {
            Result r;
            r.value_ = std::move(value);
            r.ok_ = true;
            return r;
        }

        /// @brief 构造失败的 Result，直接传入已构造的 Error 对象。
        static Result Fail(Error e) {
            Result r;
            r.value_ = std::move(e);
            r.ok_ = false;
            return r;
        }

        /// @brief 构造失败的 Result，从错误码与消息生成 Error。
        /// @param code 错误码（ErrorCodes.h 预定义常量）。
        /// @param msg 简短描述。
        /// @param data 可选的结构化诊断数据。
        static Result Fail(int code, std::string msg, Json data = {}) {
            return Fail(Error{code, std::move(msg), std::move(data)});
        }

        /// @brief 构造成功的 Result（仅 Result\<std::monostate\> 可用）。
        /// @pre T == std::monostate
        static Result Ok() {
            Result r;
            r.value_ = T{};
            r.ok_ = true;
            return r;
        }

        /// @}

        /// @name 状态判定
        /// @{

        /// @brief 返回 true 表示操作成功，Value() 可安全调用。
        [[nodiscard]] bool IsOk() const {
            return ok_;
        }

        /// @brief 隐式 bool 转换，等价于 IsOk()。
        explicit operator bool() const {
            return ok_;
        }

        /// @}

        /// @name 值访问（debug 断言保护）
        /// @{

        /// @brief 获取成功值的可变引用。
        /// @pre IsOk() == true，违反则 trigger debug 断言（NDEBUG 下 UB）。
        T& Value() {
            assert(ok_);
            return std::get<T>(value_);
        }

        /// @brief 获取成功值的只读引用。
        const T& Value() const {
            assert(ok_);
            return std::get<T>(value_);
        }

        /// @brief 移动取出成功值，调用后 Result 处于未定义状态。
        /// @pre IsOk() == true。
        T TakeValue() {
            assert(ok_);
            return std::move(std::get<T>(value_));
        }

        /// @brief 获取错误的可变引用。
        /// @pre IsOk() == false。
        Error& GetError() {
            assert(!ok_);
            return std::get<Error>(value_);
        }

        /// @brief 获取错误的只读引用。
        [[nodiscard]] const Error& GetError() const {
            assert(!ok_);
            return std::get<Error>(value_);
        }

        /// @}

    private:
        Result() = default;
        /// @brief variant 存储：成功时持有 T，失败时持有 Error。默认初始化为空 Error。
        std::variant<T, Error> value_{Error{}};
        /// @brief 成功标记，false 时 value_ 中的 variant 持有 Error。
        bool ok_ = false;
    };

    /// @brief 无值 Result 别名，用于仅需报告成功/失败的业务方法（如 connect/disconnect）。
    using Err = Result<std::monostate>;
} // namespace sixer
