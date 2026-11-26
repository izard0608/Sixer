#pragma once
/// @file MockOpenOCD.h
/// @brief Mock OpenOCD telnet 服务器 — 用于 S2 无硬件集成测试。
///
/// 监听指定 TCP 端口，对预定义 OpenOCD 命令返回 golden 样本输出，
/// 支持延迟/断开脚本化注入。
///
/// 使用示例（测试代码内）：
/// @code
///   MockOpenOCD mock;
///   mock.Start(14444);
///   // ... telnet 127.0.0.1:14444, 发送命令, 收响应 ...
///   mock.Stop();
/// @endcode
///
/// 命令行独立启动：
/// @code
///   ./mock_openocd --port 4444
/// @endcode

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace sixer::testing {

/// @brief Mock OpenOCD telnet 服务器。
///
/// 特性：
/// - 预定义命令 → golden 输出映射（flash info / halt / program / reset halt）。
/// - 特殊命令 `INJECT_DELAY:<ms>` 延迟后续响应。
/// - 特殊命令 `INJECT_DISCONNECT` 断开连接。
/// - 未识别命令返回 "Error: invalid command\\n"。
/// - Start/Stop 可重复调用，Stop 幂等。
class MockOpenOCD {
public:
    MockOpenOCD();
    ~MockOpenOCD();

    MockOpenOCD(const MockOpenOCD&) = delete;
    MockOpenOCD& operator=(const MockOpenOCD&) = delete;

    /// @brief 启动 mock 服务器，监听指定端口。
    /// @param port TCP 监听端口。
    /// @return true 表示启动成功，false 表示端口被占用或其他错误。
    bool Start(uint16_t port);

    /// @brief 停止服务器（关闭 listener + 断开活跃连接），幂等。
    void Stop();

    /// @brief 查询服务器是否正在监听。
    [[nodiscard]] bool IsRunning() const;

private:
    /// @brief accept 循环体（运行于独立线程）。
    void AcceptLoop();

    /// @brief 处理单个客户端连接（运行于独立线程）。
    /// @param clientSock 已 accept 的客户端 socket。
    void HandleClient(uintptr_t clientSock);

    /// @brief 根据命令文本查找预设响应。
    /// @return 响应文本（含 prompt "> \\n"），未知命令返回错误文本。
    std::string LookupResponse(std::string_view cmd);

    std::atomic<bool> running_{false};
    uintptr_t listener_{INVALID_SOCKET_VAL}; // SOCKET
    uint16_t port_ = 0;
    std::thread accept_thread_;
    std::vector<std::thread> client_threads_;
    mutable std::mutex mutex_;

    // ponytail: 单连接串行化；并发连接 > 1 时改用线程池。
    int inject_delay_ms_ = 0;
    bool inject_halt_failure_ = false;

    static constexpr uintptr_t INVALID_SOCKET_VAL = static_cast<uintptr_t>(~0);
};

} // namespace sixer::testing
