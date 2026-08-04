/// @file Log.cpp
/// @brief Logger 实现：spdlog 生命周期管理、级别映射、sink 分发。

#include "Log.h"

#include <chrono>
#include <memory>

namespace sixer::log {

    namespace {
        /// @brief 返回当前 UTC epoch 毫秒数，用作日志时间戳。
        int64_t NowMs() {
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch())
                .count();
        }
    } // namespace

    /// @brief 将 sixer 日志级别枚举映射为 spdlog 等价级别。
    /// @note 使用静态局部数组 + 索引映射，O(1) 且无分支。
    spdlog::level::level_enum Logger::ToSpdlog(Level lv) {
        static constexpr spdlog::level::level_enum kMap[] = {
            spdlog::level::trace, spdlog::level::debug, spdlog::level::info,
            spdlog::level::warn, spdlog::level::err};
        const auto i = static_cast<size_t>(lv);
        return i < std::size(kMap) ? kMap[i] : spdlog::level::info;
    }

    /// @brief 构造 Logger：创建名为 "sixer" 的 spdlog stdout_color_mt logger。
    /// - stdout_color_mt 线程安全（_mt suffix），带颜色输出。
    /// - 日志格式：[epoch_ms] [级别] [sixer] 消息正文。
    Logger::Logger() {
        spdlog_ = spdlog::stdout_color_mt("sixer");
        spdlog_->set_pattern("[%E] [%^%l%$] [sixer] %v");
    }

    /// @brief 获取全局单例（C++11 静态局部变量保证线程安全初始化）。
    Logger& Logger::Instance() {
        static Logger inst;
        return inst;
    }

    /// @brief 设置运行时日志级别，同时同步到 spdlog 内部。
    /// @param lv 新的日志级别阈值，低于此级别的消息被丢弃。
    void Logger::SetLevel(Level lv) {
        level_.store(static_cast<uint8_t>(lv), std::memory_order_relaxed);
        spdlog_->set_level(ToSpdlog(lv));
    }

    /// @brief 返回当前运行时日志级别。
    /// @return 当前生效的日志级别枚举值。
    Level Logger::GetLevel() const {
        return static_cast<Level>(level_.load(std::memory_order_relaxed));
    }

    /// @brief 追加滚动文件输出 sink 到 spdlog。
    /// @note basic_file_sink_mt 线程安全，truncate=false 为追加模式。
    void Logger::SetFile(std::string path) {
        file_path_ = std::move(path);
        if (!file_path_.empty()) {
            auto file_sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(file_path_, true);
            spdlog_->sinks().push_back(std::move(file_sink));
        }
    }

    /// @brief 注入自定义日志 sink，替代 spdlog 默认输出路径。
    /// @param sink 回调函数，接收组装好的 Entry 结构体。
    /// @note 用于测试/CLI 自定义输出；设置后 Log() 将跳过 spdlog，直接回调 sink。
    void Logger::SetSink(std::function<void(const Entry&)> sink) {
        sink_ = std::move(sink);
    }

    /// @brief 记录一条日志：经级别过滤后分派到自定义 sink 或 spdlog。
    /// @param lv 日志级别。
    /// @param scope 日志范围/模块名（如 "Flash", "Debug"）。
    /// @param msg 日志正文。
    /// @param data 附加 JSON 数据，可选；非 null 时会内联 dump 到消息尾部。
    /// @note 双路径分派：若已 SetSink() 则走回调路径，否则走 spdlog 默认输出。
    void Logger::Log(Level lv, std::string scope, std::string msg, nlohmann::json data) const {
        // 二次级别过滤：Log 可能从 Logf 以外的调用路径进入。
        if (static_cast<uint8_t>(lv) < level_.load(std::memory_order_relaxed))
            return;
        if (sink_) {
            // 测试/自定义 sink 路径：组装 Entry 后回调。
            const Entry e{.ts = NowMs(), .level = lv, .scope = std::move(scope), .msg = std::move(msg), .data = std::move(data)};
            sink_(e);
            return;
        }
        // spdlog 默认路径：scope 与 msg 拼接，data dump 为内联 JSON。
        std::string full_msg = std::string(scope) + ": " + msg;
        if (!data.is_null())
            full_msg += " " + data.dump();
        spdlog_->log(ToSpdlog(lv), full_msg);
    }

} // namespace sixer::log
