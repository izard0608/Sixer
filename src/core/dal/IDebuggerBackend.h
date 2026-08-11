#pragma once
/// @file IDebuggerBackend.h
/// @brief 调试器后端抽象接口 — 新调试器（J-Link/pyOCD）只需实现本接口即可接入 DAL。
///
/// 方法返回 Result<T> / Status，-fno-exceptions 环境下禁止裸抛异常。
/// S2 阶段仅 ExecuteCommand / Connect / Disconnect 有真实实现；
/// 其余调试通道方法在 OpenOcdAdapter 中返回 -6002（kErrNotImplemented），S6 填充。

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "Breakpoint.h"
#include "RegisterBank.h"
#include "TargetEvent.h"
#include "TelnetParser.h"
#include "core/util/Error.h"

namespace sixer::dal {

/// @brief 调试器后端抽象：封装与具体调试器（OpenOCD/J-Link/pyOCD）的通信协议。
///
/// 每个方法对应一条调试操作。S2 仅 telnet 通道有真实实现；
/// 其余方法在 OpenOcdAdapter 中返回 kErrNotImplemented，S6 RDP 扩展后填充。
///
/// 新增调试器后端只需实现本接口全部方法，不触碰上层代码。
class IDebuggerBackend {
public:
    virtual ~IDebuggerBackend() = default;

    /// @name 生命周期
    /// @{

    /// @brief 建立与调试器的连接（telnet socket connect + banner 排空）。
    /// @return Ok 表示连接就绪；Fail 返回 kErrTimeout / kErrOpenocdStart 等。
    virtual Status Connect() = 0;

    /// @brief 断开与调试器的连接（shutdown + close socket），幂等。
    virtual void Disconnect() = 0;

    /// @}

    /// @name 命令通道（telnet，S2 实现）
    /// @{

    /// @brief 经 telnet 发送命令并返回结构化响应。
    ///
    /// 内部流程：send(cmd + "\n") → recv 直到 prompt 或超时 → TelnetOutputParser::Parse()。
    /// @param cmd 要执行的 OpenOCD 命令文本（不含换行符）。
    /// @return Ok(TelnetResponse) 命令已被执行，ok 字段指示命令成功与否；
    ///         Fail 表示通信层失败（超时/连接断开）。
    virtual Result<TelnetResponse> ExecuteCommand(const std::string& cmd) = 0;

    /// @}

    /// @name 调试通道（RDP，S6 实现；S2 全部返回 -6002）
    /// @{

    virtual Status Halt() = 0;
    virtual Status Resume() = 0;
    virtual Status Step() = 0;
    virtual Status Reset(ResetKind t) = 0;
    virtual Result<std::vector<uint8_t>> ReadMemory(uint64_t addr, size_t len) = 0;
    virtual Status WriteMemory(uint64_t addr, const uint8_t* data, size_t len) = 0;
    virtual Result<RegisterBank> ReadRegisters() = 0;
    virtual Status WriteRegister(std::string_view name, uint64_t value) = 0;
    virtual Status SetBreakpoint(const Breakpoint& bp) = 0;
    virtual Status ClearBreakpoint(const Breakpoint& bp) = 0;

    /// @}

    /// @name 事件回调
    /// @{

    /// @brief 注册后端事件的接收回调（如探针丢失、目标暂停等）。
    ///
    /// 回调在内部线程中调用，消费者应尽快返回，避免阻塞 IO。
    /// 传空 std::function 清除之前的回调。
    virtual void SetEventSink(std::function<void(const TargetEvent&)> sink) = 0;

    /// @}
};

} // namespace sixer::dal
