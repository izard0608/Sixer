#pragma once
/// @file DeviceController.h
/// @brief DAL 统一门面 — 包装 OpenOcdProcess + OpenOcdAdapter，对上层暴露单一设备句柄。
///
/// M2/M3/M4/M7 全部通过 DeviceController 消费 DAL 能力，不直接触碰 OpenOCD 进程或 socket。
///
/// ponytail: 上帝门面——新调试能力需同步改 门面+后端+Mock 三处。
/// 单个后端可接受；后端 #2 出现时切成能力切片（IExecControl/IMemoryAccess/...），现在不抽象。

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "Breakpoint.h"
#include "OpenOcdAdapter.h"
#include "OpenOcdProcess.h"
#include "RegisterBank.h"
#include "TargetConfig.h"
#include "TargetEvent.h"
#include "TelnetParser.h"
#include "core/util/Error.h"
#include "core/util/EventBus.h"

namespace sixer::dal {

/// @brief DAL 统一门面：进程生命周期 + 命令通道 + 调试能力 + 事件订阅 + 独占锁。
///
/// 对上层（M2 Flash / M3 Debug / M4 Trace / M5 Service）暴露为单一入口。
/// 内部组合 OpenOcdProcess（进程管理）与 OpenOcdAdapter（telnet 协议），
/// 事件经内部 EventBus\<TargetEvent\> 广播。
///
/// 使用示例：
/// @code
///   DeviceController dev;
///   auto st = dev.Connect(cfg);
///   if (!st) { /* 处理连接失败 */ }
///
///   auto sid = dev.OnEvent([](const TargetEvent& e) {
///     // 处理目标事件
///   });
///
///   auto r = dev.ExecuteCommand("flash info");
///   if (r && r->Value().ok) {
///     std::cout << r->Value().output << "\n";
///   }
///
///   dev.Disconnect();
/// @endcode
class DeviceController {
public:
    DeviceController();
    ~DeviceController();

    DeviceController(const DeviceController&) = delete;
    DeviceController& operator=(const DeviceController&) = delete;
    DeviceController(DeviceController&&) = delete;
    DeviceController& operator=(DeviceController&&) = delete;

    // ========================================================================
    //  生命周期
    // ========================================================================

    /// @brief 建立到目标设备的连接。
    ///
    /// 内部流程：
    /// 1. 校验 cfg.executable 非空。
    /// 2. OpenOcdProcess::Start(cfg) — 拉起进程 + 等待端口就绪。
    /// 3. 创建 OpenOcdAdapter + Connect() — telnet socket 连接 + 排空 banner。
    /// 4. 注册进程事件回调 → 转发到内部 EventBus。
    /// 5. 发布 kConnected 事件。
    ///
    /// @param cfg 目标连接配置。
    /// @return Ok 表示全链路就绪；Fail 返回对应错误码与描述。
    Status Connect(const TargetConfig& cfg);

    /// @brief 断开与目标设备的连接（幂等）。
    ///
    /// 内部流程：
    /// 1. 若适配器存在，Disconnect + 销毁。
    /// 2. OpenOcdProcess::Stop() — 优雅退出/强杀。
    /// 3. 发布 kDisconnected 事件。
    void Disconnect();

    /// @brief 查询当前是否已连接（进程就绪 + telnet socket 打开）。
    [[nodiscard]] bool IsConnected() const;

    // ========================================================================
    //  命令通道（telnet → TelnetOutputParser 结构化返回）
    // ========================================================================

    /// @brief 经 telnet 发送 OpenOCD 命令并返回结构化响应。
    ///
    /// 转发到 OpenOcdAdapter::ExecuteCommand，内部经 TelnetOutputParser 解析。
    ///
    /// @param cmd OpenOCD 命令文本（不含换行符）。
    /// @return Ok(TelnetResponse{ok, output, error_text, code}) 含结构化结果。
    Result<TelnetResponse> ExecuteCommand(const std::string& cmd) const;

    // ========================================================================
    //  调试通道（执行控制经 telnet；数据操作经 GDB-RSP）
    // ========================================================================

    /// @name 调试通道 — 由后端分别通过 telnet 与 GDB-RSP 实现。
    /// @{

    Status Halt() const;
    Status Resume() const;
    Status Step() const;
    Status Reset(ResetKind t) const;
    Result<std::vector<uint8_t>> ReadMemory(uint64_t addr, size_t len) const;
    Status WriteMemory(uint64_t addr, const std::vector<uint8_t>& data) const;
    Result<RegisterBank> ReadRegisters() const;
    Status WriteRegister(std::string_view name, uint64_t value) const;
    Status SetBreakpoint(const Breakpoint& bp) const;
    Status ClearBreakpoint(const Breakpoint& bp) const;

    /// @}

    // ========================================================================
    //  事件订阅
    // ========================================================================

    /// @brief 订阅目标事件（连接/断开/暂停/断点/探针丢失等）。
    /// @param cb 事件回调，在 EventBus 派发线程中调用，应尽快返回。
    /// @return 订阅句柄，用于取消订阅（EventBus::Unsubscribe）。
    util::SubscriptionId OnEvent(std::function<void(const TargetEvent&)> cb);
    void RemoveEvent(util::SubscriptionId id);

    // ========================================================================
    //  独占锁
    // ========================================================================

    /// @brief 获取设备独占锁，用于烧写等不可中断的操作。
    ///
    /// 锁持有期间，调试/trace 操作应返回 kErrTargetBusy（-2003）。
    ///
    /// @param wait 最大等待时间。0 表示 try_lock（不等待）。
    /// @return unique_lock 对象，析构时自动释放；未获取到时返回空锁
    ///         （调用方检测 owns_lock()）。
    /// @note 返回的锁析构时自动释放互斥体。
    std::unique_lock<std::timed_mutex> AcquireExclusive(std::chrono::milliseconds wait);

private:
    /// @brief 转发事件到内部 EventBus（作为 OpenOcdProcess 的 event callback）。
    void OnProcessEvent(const TargetEvent& e);

    /// @brief 发布事件到 EventBus 的便捷方法。
    void PublishEvent(TargetEvent::Type type, std::string detail = {}, uint64_t pc = 0);

    TargetConfig cfg_;
    OpenOcdProcess process_;
    std::unique_ptr<OpenOcdAdapter> adapter_;
    util::EventBus<TargetEvent> event_bus_;
    std::timed_mutex exclusive_mutex_;
};

} // namespace sixer::dal
