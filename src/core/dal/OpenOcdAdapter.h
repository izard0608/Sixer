#pragma once
/// @file OpenOcdAdapter.h
/// @brief OpenOCD telnet 适配器 — 实现 IDebuggerBackend，经 telnet socket 收发命令。
///
/// telnet 命令通道实现连接、通用命令及基础执行控制；数据访问和断点操作
/// 通过 OpenOCD GDB server 的 GDB-RSP 通道实现。

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

#include "IDebuggerBackend.h"
#include "GdbRemoteClient.h"
#include "TargetConfig.h"
#include "TelnetParser.h"

// WinSock2 类型前置声明（头文件不引入 windows.h）
// SOCKET = UINT_PTR = pointer-sized unsigned int on Win32
using SocketHandle = uintptr_t;

namespace sixer::dal {

/// @brief OpenOCD telnet 通道适配器，封装 telnet socket 的完整生命周期。
///
/// 内部通过 WinSock2 TCP socket 连接 OpenOCD telnet 端口（默认 4444），
/// 发送命令文本并接收响应，经 TelnetOutputParser 结构化后返回。
///
/// 使用示例：
/// @code
///   TargetConfig cfg;
///   cfg.telnet_port = 4444;
///   cfg.cmd_timeout = std::chrono::seconds(30);
///
///   OpenOcdAdapter adapter(cfg);
///   auto st = adapter.Connect();
///   if (!st) { /* 连接失败 */ }
///
///   auto r = adapter.ExecuteCommand("flash info");
///   if (r && r->Value().ok) {
///       std::cout << r->Value().output << "\n";
///   }
///
///   adapter.Disconnect();
/// @endcode
class OpenOcdAdapter final : public IDebuggerBackend {
public:
    /// @brief 构造适配器并绑定目标配置。
    /// @param cfg 目标连接配置（端口、超时等），内部保存副本。
    explicit OpenOcdAdapter(TargetConfig cfg);

    /// @brief 析构时自动断开连接。
    ~OpenOcdAdapter() override;

    OpenOcdAdapter(const OpenOcdAdapter&) = delete;
    OpenOcdAdapter& operator=(const OpenOcdAdapter&) = delete;
    OpenOcdAdapter(OpenOcdAdapter&&) = delete;
    OpenOcdAdapter& operator=(OpenOcdAdapter&&) = delete;

    // ========================================================================
    //  IDebuggerBackend 实现
    // ========================================================================

    /// @brief 建立 telnet 连接：创建 TCP socket → connect → 排空 OpenOCD banner。
    /// @return Ok 表示连接就绪；Fail(kErrTimeout) 表示超时；
    ///         Fail(kErrOpenocdStart) 表示 socket/connect 失败。
    Status Connect() override;

    /// @brief 断开 telnet 连接（shutdown + close），幂等。
    void Disconnect() override;

    /// @brief 经 telnet 发送命令并返回解析后的结构化响应。
    ///
    /// 流程：send(cmd + "\n") → recv 循环直到 prompt(>) 或超时 →
    /// TelnetOutputParser::Parse()。
    ///
    /// @param cmd OpenOCD 命令文本，不含换行符。
    /// @return Ok(TelnetResponse) 含结构化结果；Fail 表示传输层失败。
    Result<TelnetResponse> ExecuteCommand(const std::string& cmd) override;

    /// @brief 注册事件回调（当前仅转发 ProbeLost 等进程级事件）。
    void SetEventSink(std::function<void(const TargetEvent&)> sink) override;

    // ---- 基础执行控制（OpenOCD telnet 命令）----

    Status Halt() override;
    Status Resume() override;
    Status Step() override;
    Status Reset(ResetKind t) override;
    Result<std::vector<uint8_t>> ReadMemory(uint64_t addr, size_t len) override;
    Status WriteMemory(uint64_t addr, const uint8_t* data, size_t len) override;
    Result<RegisterBank> ReadRegisters() override;
    Status WriteRegister(std::string_view name, uint64_t value) override;
    Status SetBreakpoint(const Breakpoint& bp) override;
    Status ClearBreakpoint(const Breakpoint& bp) override;

    /// @brief 查询是否已连接。
    [[nodiscard]] bool IsConnected() const;

private:
    /// @brief 执行控制命令并将 OpenOCD 命令错误转换为 Status。
    Status ExecuteControlCommand(const std::string& command);

    /// @brief 发送命令文本（追加 "\n"）。
    /// @return Ok 表示 send 成功；Fail 表示 socket 已断开或发送错误。
    Status SendLine(const std::string& line) const;

    /// @brief 读取响应直到检测到 OpenOCD prompt（行首 '>'）或超时。
    ///
    /// 使用 select() + recv()，单次读取超时 200ms，累计不超过 cfg_.cmd_timeout。
    /// @return 累积的原始响应文本（含 prompt 行，由 TelnetOutputParser 过滤）；
    ///         超时或 socket 错误时返回 Fail。
    Result<std::string> ReadUntilPrompt() const;

    /// @brief 排空连接建立后 OpenOCD 发送的 banner 信息。
    /// @return Ok 表示 banner 已排空。若排空过程中 socket 断开则返回 Fail。
    Status DrainBanner() const;

    /// @brief 关闭 socket（shutdown + closesocket），幂等。
    void CloseSocket();

    TargetConfig cfg_;
    GdbRemoteClient gdb_;
    SocketHandle sock_{INVALID_SOCKET_VAL};
    std::function<void(const TargetEvent&)> event_sink_;
    mutable std::mutex mutex_;

    static constexpr SocketHandle INVALID_SOCKET_VAL = static_cast<SocketHandle>(~0);
};

} // namespace sixer::dal
