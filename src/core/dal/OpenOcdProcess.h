#pragma once
/// @file OpenOcdProcess.h
/// @brief OpenOCD 子进程生命周期管理 — 拉起/探活/优雅退出/强杀。
///
/// 状态机：kStopped → kStarting → kReady → (kStopped | kError)
/// 通过内部监控线程检测进程异常退出并触发 ProbeLost 事件回调。

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "TargetConfig.h"
#include "TargetEvent.h"
#include "core/util/Error.h"

namespace sixer::dal {

/// @brief OpenOCD 子进程生命周期管理器（RAII）。
///
/// 职责：拉起 OpenOCD 进程、轮询 telnet 端口直到就绪或超时、
/// 监控进程异常退出、优雅退出 / 超时强杀。
///
/// 不负责 telnet 协议通信——命令收发由 OpenOcdAdapter 通过 socket 完成。
///
/// 状态机：
/// @code
///   kStopped ──Start()──▶ kStarting ──端口就绪──▶ kReady
///       ▲                    │  ▲                    │
///       │                    ▼  │                    ▼
///       │    Stop()/crash  kError  ─────crash──────┘
///       └────────────────────┘          Stop()
/// @endcode
///
/// 使用示例：
/// @code
///   OpenOcdProcess proc;
///   proc.SetEventCallback([](const TargetEvent& e) {
///     // 处理 kProbeLost
///   });
///   auto st = proc.Start(cfg);
///   if (!st) { /* 启动失败 */ }
///   // ... 使用过程中 ...
///   proc.Stop();  // 优雅退出
/// @endcode
class OpenOcdProcess {
public:
    /// @brief 进程生命周期状态。
    enum class State : uint8_t {
        kStopped,   ///< 未启动或已完全停止。
        kStarting,  ///< Start() 已调用，等待端口就绪。
        kReady,     ///< 端口就绪，进程正常运行。
        kError,     ///< 进程崩溃或启动失败。
    };

    OpenOcdProcess();
    ~OpenOcdProcess();

    OpenOcdProcess(const OpenOcdProcess&) = delete;
    OpenOcdProcess& operator=(const OpenOcdProcess&) = delete;
    OpenOcdProcess(OpenOcdProcess&&) = delete;
    OpenOcdProcess& operator=(OpenOcdProcess&&) = delete;

    /// @brief 启动 OpenOCD 子进程，阻塞等待 telnet 端口就绪或超时。
    /// @param cfg 目标连接配置；需要 executable（必填）、telnet_port、connect_timeout。
    /// @return Ok 表示进程启动且端口在超时内就绪；
    ///         Fail(kErrOpenocdStart) 表示 CreateProcess 失败；
    ///         Fail(kErrTimeout) 表示端口在 connect_timeout 内未就绪。
    Status Start(const TargetConfig& cfg);

    /// @brief 停止子进程：先优雅等待，超时后强杀。
    ///
    /// 若状态为 kReady，先等待进程自然退出（2 秒），
    /// 超时则调用 TerminateProcess 强杀并等待终止完成。
    /// 若状态为 kStopped，调用为 no-op。
    /// 之后 join 监控线程并重置状态为 kStopped。
    void Stop();

    /// @brief 查询进程是否仍在运行（句柄有效且 WaitForSingleObject 未触发）。
    /// @retval true   进程正在运行。
    /// @retval false  进程已退出或未启动，或句柄无效。
    [[nodiscard]] bool IsAlive() const;

    /// @brief 查询当前状态（线程安全）。
    [[nodiscard]] State GetState() const;

    /// @brief 注册进程异常退出的事件回调。
    ///
    /// 进程非正常退出（崩溃或被强制终止且非 Stop() 调用）时，
    /// 监控线程触发回调，传入 TargetEvent::kProbeLost。
    ///
    /// @param cb 回调函数。传空 std::function 则清除之前的回调。
    void SetEventCallback(std::function<void(const TargetEvent&)> cb);

private:
    /// @brief 监控线程体：WaitForSingleObject 阻塞等待进程句柄。
    ///
    /// 句柄被触发（进程退出）时，若非 watchdog_stop_ 导致的正常停止，
    /// 则设置状态为 kError 并触发 ProbeLost 回调。
    void WatchdogLoop();

    /// @brief TCP connect 试探 127.0.0.1:port，成则返回 true。
    /// @note 每次 probe 超时 200ms。调用方自行轮询与累计超时。
    static bool ProbePort(uint16_t port);

    /// @brief 线程安全的状态写入。
    void SetState(State s);

    /// @brief 构建传给 CreateProcess 的完整命令行。
    static std::string BuildCmdLine(const TargetConfig& cfg);

    mutable std::mutex mutex_;
    State state_ = State::kStopped;

    // ponytail: void* 存进程/线程句柄，头文件不引入 windows.h。
    // HANDLE = void* on Win32; 全部转型在 .cpp 中完成。
    void* process_handle_ = nullptr;
    uint16_t telnet_port_ = 4444;
    std::chrono::milliseconds connect_timeout_{30000};

    std::function<void(const TargetEvent&)> event_cb_;

    // 监控线程，WaitForSingleObject 阻塞，Stop() 时 TerminateProcess 唤醒并 join。
    // ponytail: 一个线程够用；进程数 > 1 时改 jthread 或线程池。
    std::thread watchdog_;
    std::atomic<bool> watchdog_stop_{false};
};

/// @brief 将 State 枚举转为可读字符串，用于日志/调试。
/// @return "Stopped" | "Starting" | "Ready" | "Error" | "?"
inline const char* ToString(OpenOcdProcess::State s) {
    using S = OpenOcdProcess::State;
    switch (s) {
    case S::kStopped:  return "Stopped";
    case S::kStarting: return "Starting";
    case S::kReady:    return "Ready";
    case S::kError:    return "Error";
    }
    return "?";
}

} // namespace sixer::dal
