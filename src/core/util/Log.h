#pragma once
/// @file Log.h
/// @brief 结构化日志子系统 — 基于 spdlog/fmt 的薄封装。
///
/// 核心概念：
/// - 每条日志携带 scope 字段，标识来源模块（dal/debug/flash/trace/profiler/server/mcp/project）。
/// - 两种日志路径：Log（直接传 json data）和 Logf（fmt 占位符格式）。
/// - 级别过滤：Logf 在格式化之前判定阈值，热路径可安全调用低级别日志而无开销。
/// - 测试注入：SetSink 可替换 spdlog 默认输出为自定义回调。
///
/// 使用示例：
/// @code
///   SIXER_LOGI("flash", "write sector {} @ 0x{:08X}", sector, addr);
///   Logger::Instance().Log(Level::kWarn, "trace", "overflow", json_data);
/// @endcode

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/sinks/basic_file_sink.h>

namespace sixer::log {

    // ========================================================================
    //  Level — 日志级别
    // ========================================================================

    /// @brief 日志级别枚举，与 spdlog 的 trace→error 五级一一对应。
    enum class Level : uint8_t { kTrace = 0, kDebug = 1, kInfo = 2, kWarn = 3, kError = 4 };

    // ========================================================================
    //  Entry — 结构化日志条目
    // ========================================================================

    /// @brief 一次性日志条目，在 Logger 与注入 sink 之间传递。
    struct Entry {
        /// @brief UTC epoch 毫秒时间戳。
        int64_t ts;
        /// @brief 日志级别。
        Level level;
        /// @brief 来源模块标识，固定值之一：dal/debug/flash/trace/profiler/server/mcp/project。
        std::string scope;
        /// @brief 已格式化的日志正文。
        std::string msg;
        /// @brief 可选的结构化附加数据，可为 null。
        nlohmann::json data;
    };

    // ========================================================================
    //  Logger — 单例日志管理器
    // ========================================================================

    /// @brief 全局日志单例，封装 spdlog 提供控制台 + 滚动文件输出。
    ///
    /// 默认输出到带颜色的 stderr，可通过 SetFile 追加滚动文件输出。
    /// SetSink 注入自定义回调后，spdlog 默认路径被屏蔽——主要用于单元测试捕获日志。
    ///
    /// @note 线程安全：所有公开方法内部持互斥锁或原子操作，可跨线程调用。
    class Logger {
    public:
        /// @brief 获取全局唯一 Logger 实例（线程安全的静态局部变量）。
        static Logger& Instance();

        Logger(const Logger&) = delete;
        Logger& operator=(const Logger&) = delete;

        /// @brief 设置最低输出级别，低于此级别的日志被静默丢弃。
        /// @note 级别过滤在 Logf 模板中由原子读 + 分支实现，格式化前即返回，热路径零开销。
        void SetLevel(Level lv);
        /// @brief 查询当前级别阈值。
        [[nodiscard]] Level GetLevel() const;

        /// @brief 追加滚动文件输出。已存在的文件不被清空（append 模式）。
        /// @param path 日志文件路径。空字符串不添加（但不清除已有文件 sink）。
        void SetFile(std::string path);

        /// @brief 注入自定义日志接收器，替换 spdlog 默认控制台/文件输出。
        /// @param sink 接收每条日志条目的回调。传入空 std::function 恢复默认输出。
        void SetSink(std::function<void(const Entry&)> sink);

        /// @brief 记录一条结构化日志（直接传 JSON data）。
        /// @param lv   日志级别。
        /// @param scope 来源模块标识。
        /// @param msg  日志正文。
        /// @param data 可选的结构化附加数据。
        void Log(Level lv, std::string scope, std::string msg, nlohmann::json data = {}) const;

        /// @brief 记录一条格式化日志（fmt 风格占位符）。
        ///
        /// 级别判定在格式化前执行，低于阈值时零开销返回。
        ///
        /// @tparam A 格式化参数包，自动推导。
        /// @param lv   日志级别。
        /// @param scope 来源模块标识。
        /// @param fmt  fmt 格式串，包含 {} 占位符。
        /// @param a   格式化参数。
        template <typename... A>
        void Logf(Level lv, std::string scope, spdlog::format_string_t<A...> fmt, A&&... a) {
            if (static_cast<uint8_t>(lv) < level_.load(std::memory_order_relaxed))
                return;
            Log(lv, std::move(scope), fmt::format(fmt, std::forward<A>(a)...));
        }

    private:
        Logger();

        /// @brief 将 sixer::log::Level 映射为 spdlog::level::level_enum。
        static spdlog::level::level_enum ToSpdlog(Level lv);

        /// @brief 底层 spdlog logger 实例（stdout_color_mt，thread-safe）。
        std::shared_ptr<spdlog::logger> spdlog_;
        /// @brief 当前级别阈值（原子变量，支持 relaxed 读取）。
        std::atomic<uint8_t> level_{static_cast<uint8_t>(Level::kInfo)};
        /// @brief 日志文件路径，空表示无文件输出。
        std::string file_path_;
        /// @brief 自定义 sink 回调，非空时绕过 spdlog 默认路径。
        std::function<void(const Entry&)> sink_;
    };

    // ========================================================================
    //  宏族 — 便捷日志调用
    // ========================================================================

    /// @def SIXER_LOG(scope, level, ...)
    /// @brief 通用日志宏，展开为 Logger::Instance().Logf(level, scope, fmt, args...)
#define SIXER_LOG(scope, level, ...) \
    ::sixer::log::Logger::Instance().Logf(level, scope, __VA_ARGS__)
    /// @brief TRACE 级别日志宏。
#define SIXER_LOGT(scope, ...)      SIXER_LOG(scope, ::sixer::log::Level::kTrace, __VA_ARGS__)
    /// @brief DEBUG 级别日志宏。
#define SIXER_LOGD(scope, ...)      SIXER_LOG(scope, ::sixer::log::Level::kDebug, __VA_ARGS__)
    /// @brief INFO 级别日志宏。
#define SIXER_LOGI(scope, ...)      SIXER_LOG(scope, ::sixer::log::Level::kInfo, __VA_ARGS__)
    /// @brief WARN 级别日志宏。
#define SIXER_LOGW(scope, ...)      SIXER_LOG(scope, ::sixer::log::Level::kWarn, __VA_ARGS__)
    /// @brief ERROR 级别日志宏。
#define SIXER_LOGE(scope, ...)      SIXER_LOG(scope, ::sixer::log::Level::kError, __VA_ARGS__)

} // namespace sixer::log
