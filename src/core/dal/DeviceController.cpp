/// @file DeviceController.cpp
/// @brief DeviceController 实现 — 编织 OpenOcdProcess + OpenOcdAdapter 为统一门面。

#include "DeviceController.h"

#include <utility>

#include "core/util/ErrorCodes.h"
#include "core/util/Log.h"

namespace sixer::dal {

// ========================================================================
//  构造 / 析构
// ========================================================================

DeviceController::DeviceController() = default;

DeviceController::~DeviceController() {
    Disconnect();
}

// ========================================================================
//  Connect
// ========================================================================

Status DeviceController::Connect(const TargetConfig& cfg) {
    if (cfg.executable.empty()) {
        return Status::Fail(kErrOpenocdStart,
                           "OpenOCD executable path is empty",
                           {{"config", "executable"}});
    }

    if (IsConnected()) {
        return Status::Fail(kErrOpenocdStart,
                           "Already connected; disconnect first");
    }

    cfg_ = cfg;
    SIXER_LOGI("dal", "DeviceController::Connect — starting OpenOCD ({})",
               cfg_.executable);

    // 1) 拉起 OpenOCD 子进程
    if (Status procStatus = process_.Start(cfg_); !procStatus) {
        SIXER_LOGE("dal", "OpenOCD process start failed: {}",
                   procStatus.GetError().message);
        return procStatus;
    }

    // 2) 创建适配器并建立 telnet 连接
    adapter_ = std::make_unique<OpenOcdAdapter>(cfg_);

    if (Status connStatus = adapter_->Connect(); !connStatus) {
        SIXER_LOGE("dal", "Telnet connect failed: {}",
                   connStatus.GetError().message);
        // 清理：断开适配器并停止进程
        adapter_->Disconnect();
        adapter_.reset();
        process_.Stop();
        return connStatus;
    }

    // 3) 注册进程事件转发：崩溃/失去探针 → EventBus
    process_.SetEventCallback([this](const TargetEvent& e) {
        OnProcessEvent(e);
    });

    // 4) 发布连接事件
    PublishEvent(TargetEvent::Type::kConnected, "Connected to OpenOCD");

    SIXER_LOGI("dal", "DeviceController::Connect — ready");
    return Status::Ok();
}

// ========================================================================
//  Disconnect
// ========================================================================

void DeviceController::Disconnect() {
    SIXER_LOGI("dal", "DeviceController::Disconnect");

    // 清除进程事件回调（防止 Stop() 期间触发）
    process_.SetEventCallback({});

    // 先断开 telnet
    if (adapter_) {
        adapter_->Disconnect();
        adapter_.reset();
    }

    // 再停止进程
    process_.Stop();

    // 发布断开事件
    PublishEvent(TargetEvent::Type::kDisconnected, "Disconnected from OpenOCD");
}

// ========================================================================
//  IsConnected
// ========================================================================

bool DeviceController::IsConnected() const {
    return adapter_ && adapter_->IsConnected() &&
           process_.GetState() == OpenOcdProcess::State::kReady;
}

// ========================================================================
//  ExecuteCommand
// ========================================================================

Result<TelnetResponse> DeviceController::ExecuteCommand(const std::string& cmd) const {
    if (!adapter_) {
        return Result<TelnetResponse>::Fail(kErrTargetNotConnected,
                                           "Not connected; call Connect() first");
    }
    return adapter_->ExecuteCommand(cmd);
}

// ========================================================================
//  调试通道 — 委托 adapter
// ========================================================================

Status DeviceController::Halt() const {
    if (!adapter_)
        return Status::Fail(kErrTargetNotConnected, "Not connected");
    return adapter_->Halt();
}

Status DeviceController::Resume() const {
    if (!adapter_)
        return Status::Fail(kErrTargetNotConnected, "Not connected");
    return adapter_->Resume();
}

Status DeviceController::Step() const {
    if (!adapter_)
        return Status::Fail(kErrTargetNotConnected, "Not connected");
    return adapter_->Step();
}

Status DeviceController::Reset(const ResetKind t) const {
    if (!adapter_)
        return Status::Fail(kErrTargetNotConnected, "Not connected");
    return adapter_->Reset(t);
}

Result<std::vector<uint8_t>> DeviceController::ReadMemory(const uint64_t addr,
                                                          const size_t len) const {
    if (!adapter_)
        return Result<std::vector<uint8_t>>::Fail(kErrTargetNotConnected,
                                                  "Not connected");
    return adapter_->ReadMemory(addr, len);
}

Status DeviceController::WriteMemory(const uint64_t addr,
                                     const std::vector<uint8_t>& data) const {
    if (!adapter_)
        return Status::Fail(kErrTargetNotConnected, "Not connected");
    return adapter_->WriteMemory(addr, data.data(), data.size());
}

Result<RegisterBank> DeviceController::ReadRegisters() const {
    if (!adapter_)
        return Result<RegisterBank>::Fail(kErrTargetNotConnected,
                                          "Not connected");
    return adapter_->ReadRegisters();
}

Status DeviceController::WriteRegister(const std::string_view name, const uint64_t value) const {
    if (!adapter_)
        return Status::Fail(kErrTargetNotConnected, "Not connected");
    return adapter_->WriteRegister(name, value);
}

Status DeviceController::SetBreakpoint(const Breakpoint& bp) const {
    if (!adapter_)
        return Status::Fail(kErrTargetNotConnected, "Not connected");
    return adapter_->SetBreakpoint(bp);
}

Status DeviceController::ClearBreakpoint(const Breakpoint& bp) const {
    if (!adapter_)
        return Status::Fail(kErrTargetNotConnected, "Not connected");
    return adapter_->ClearBreakpoint(bp);
}

// ========================================================================
//  事件
// ========================================================================

util::SubscriptionId DeviceController::OnEvent(
    std::function<void(const TargetEvent&)> cb) {
    return event_bus_.Subscribe(std::move(cb));
}

void DeviceController::RemoveEvent(const util::SubscriptionId id) {
    if (id != 0)
        event_bus_.Unsubscribe(id);
}

void DeviceController::OnProcessEvent(const TargetEvent& e) {
    // 如果是 ProbeLost，更新连接状态感知
    if (e.type == TargetEvent::Type::kProbeLost) {
        SIXER_LOGW("dal", "Probe lost, publishing event");
    }
    event_bus_.Publish(e);
}

void DeviceController::PublishEvent(TargetEvent::Type type,
                                    std::string detail, uint64_t pc) {
    TargetEvent e;
    e.type = type;
    e.detail = std::move(detail);
    e.pc = pc;
    event_bus_.Publish(std::move(e));
}

// ========================================================================
//  独占锁
// ========================================================================

std::unique_lock<std::timed_mutex> DeviceController::AcquireExclusive(
    std::chrono::milliseconds wait) {
    std::unique_lock<std::timed_mutex> lock(exclusive_mutex_, std::defer_lock);
    if (wait.count() == 0)
        (void)lock.try_lock();
    else
        (void)lock.try_lock_for(wait);
    return lock;
}

} // namespace sixer::dal
