#include "DebugSession.h"

#include <utility>

#include "core/util/ErrorCodes.h"

namespace sixer::debug {

DebugSession::DebugSession() {
    event_subscription_ = device_.OnEvent(
        [this](const dal::TargetEvent& event) { onTargetEvent(event); });
}

DebugSession::~DebugSession() {
    device_.RemoveEvent(event_subscription_);
    device_.Disconnect();
}

Status DebugSession::attach(const dal::TargetConfig& config) {
    std::lock_guard operation_lock(operation_mutex_);
    {
        std::lock_guard lock(mutex_);
        if (state_ != SessionState::Detached)
            return Status::Fail(kErrTargetBusy, "Debug session is already attached");
        state_ = SessionState::Connecting;
    }

    auto result = device_.Connect(config);
    std::lock_guard lock(mutex_);
    if (!result) {
        state_ = SessionState::Detached;
        return result;
    }
    state_ = SessionState::Running;
    breakpoints_.clear();
    pc_ = 0;
    return Status::Ok();
}

Status DebugSession::detach() {
    std::lock_guard operation_lock(operation_mutex_);
    device_.Disconnect();
    std::lock_guard lock(mutex_);
    state_ = SessionState::Detached;
    pc_ = 0;
    breakpoints_.clear();
    return Status::Ok();
}

SessionState DebugSession::state() const {
    std::lock_guard lock(mutex_);
    return state_;
}

uint64_t DebugSession::pc() const {
    std::lock_guard lock(mutex_);
    return pc_;
}

Result<dal::TelnetResponse> DebugSession::executeCommand(const std::string& command) {
    std::lock_guard operation_lock(operation_mutex_);
    if (!isAttached())
        return Result<dal::TelnetResponse>::Fail(kErrTargetNotConnected, "Not attached");
    return device_.ExecuteCommand(command);
}

Status DebugSession::run() {
    std::lock_guard operation_lock(operation_mutex_);
    if (!isAttached()) return notAttached();
    auto result = device_.Resume();
    if (result) {
        std::lock_guard lock(mutex_);
        state_ = SessionState::Running;
    }
    return result;
}

Status DebugSession::halt() {
    std::lock_guard operation_lock(operation_mutex_);
    if (!isAttached()) return notAttached();
    auto result = device_.Halt();
    if (result) {
        std::lock_guard lock(mutex_);
        state_ = SessionState::Halted;
    }
    return result;
}

Status DebugSession::step(StepMode mode) {
    std::lock_guard operation_lock(operation_mutex_);
    if (mode != StepMode::Into)
        return Status::Fail(kErrNotImplemented, "Step over/out is not implemented");
    if (!isAttached()) return notAttached();
    {
        std::lock_guard lock(mutex_);
        state_ = SessionState::Stepping;
    }
    auto result = device_.Step();
    std::lock_guard lock(mutex_);
    state_ = result ? SessionState::Halted : SessionState::Error;
    return result;
}

Result<dal::RegisterBank> DebugSession::readRegisters() {
    std::lock_guard operation_lock(operation_mutex_);
    if (!isAttached())
        return Result<dal::RegisterBank>::Fail(kErrTargetNotConnected, "Not attached");
    auto result = device_.ReadRegisters();
    if (result) {
        if (const auto value = result.Value().Get("pc")) {
            std::lock_guard lock(mutex_);
            pc_ = *value;
        }
    }
    return result;
}

Status DebugSession::writeRegister(std::string_view name, uint64_t value) {
    std::lock_guard operation_lock(operation_mutex_);
    if (!isAttached()) return notAttached();
    auto result = device_.WriteRegister(name, value);
    if (result && name == "pc") {
        std::lock_guard lock(mutex_);
        pc_ = value;
    }
    return result;
}

Result<std::vector<uint8_t>> DebugSession::readMemory(uint64_t addr, size_t len) {
    std::lock_guard operation_lock(operation_mutex_);
    if (!isAttached())
        return Result<std::vector<uint8_t>>::Fail(kErrTargetNotConnected, "Not attached");
    return device_.ReadMemory(addr, len);
}

Status DebugSession::writeMemory(uint64_t addr, const std::vector<uint8_t>& data) {
    std::lock_guard operation_lock(operation_mutex_);
    if (!isAttached()) return notAttached();
    return device_.WriteMemory(addr, data);
}

Result<BreakpointId> DebugSession::addBreakpoint(uint64_t addr, BreakpointKind kind) {
    std::lock_guard operation_lock(operation_mutex_);
    if (!isAttached())
        return Result<BreakpointId>::Fail(kErrTargetNotConnected, "Not attached");
    std::string id;
    {
        std::lock_guard lock(mutex_);
        id = "bp-" + std::to_string(next_breakpoint_id_++);
    }
    Breakpoint item{id, addr, kind, true, 0};
    dal::Breakpoint dal_bp{addr, 2, toDalKind(kind)};
    auto result = device_.SetBreakpoint(dal_bp);
    if (!result) return Result<BreakpointId>::Fail(result.GetError());
    std::lock_guard lock(mutex_);
    breakpoints_.emplace(id, std::move(item));
    return Result<BreakpointId>::Ok(id);
}

Status DebugSession::removeBreakpoint(const BreakpointId& id) {
    std::lock_guard operation_lock(operation_mutex_);
    if (!isAttached()) return notAttached();
    Breakpoint item;
    {
        std::lock_guard lock(mutex_);
        const auto it = breakpoints_.find(id);
        if (it == breakpoints_.end())
            return Status::Fail(kErrInvalidParams, "Unknown breakpoint id");
        item = it->second;
    }
    if (item.enabled) {
        const dal::Breakpoint dal_bp{item.addr, 2, toDalKind(item.kind)};
        auto result = device_.ClearBreakpoint(dal_bp);
        if (!result) return result;
    }
    std::lock_guard lock(mutex_);
    breakpoints_.erase(id);
    return Status::Ok();
}

Result<std::vector<Breakpoint>> DebugSession::listBreakpoints() {
    std::lock_guard lock(mutex_);
    std::vector<Breakpoint> result;
    result.reserve(breakpoints_.size());
    for (const auto& [id, breakpoint] : breakpoints_) {
        (void)id;
        result.push_back(breakpoint);
    }
    return Result<std::vector<Breakpoint>>::Ok(std::move(result));
}

Status DebugSession::setBreakpointEnabled(const BreakpointId& id, bool enabled) {
    std::lock_guard operation_lock(operation_mutex_);
    if (!isAttached()) return notAttached();
    Breakpoint item;
    {
        std::lock_guard lock(mutex_);
        const auto it = breakpoints_.find(id);
        if (it == breakpoints_.end())
            return Status::Fail(kErrInvalidParams, "Unknown breakpoint id");
        if (it->second.enabled == enabled) return Status::Ok();
        item = it->second;
    }
    const dal::Breakpoint dal_bp{item.addr, 2, toDalKind(item.kind)};
    auto result = enabled ? device_.SetBreakpoint(dal_bp) : device_.ClearBreakpoint(dal_bp);
    if (!result) return result;
    std::lock_guard lock(mutex_);
    if (auto it = breakpoints_.find(id); it != breakpoints_.end())
        it->second.enabled = enabled;
    return Status::Ok();
}

void DebugSession::onTargetEvent(const dal::TargetEvent& event) {
    std::lock_guard lock(mutex_);
    if (state_ == SessionState::Detached &&
        event.type != dal::TargetEvent::Type::kConnected)
        return;
    switch (event.type) {
    case dal::TargetEvent::Type::kConnected:
        if (state_ == SessionState::Connecting) state_ = SessionState::Running;
        break;
    case dal::TargetEvent::Type::kDisconnected:
        state_ = SessionState::Detached;
        pc_ = 0;
        break;
    case dal::TargetEvent::Type::kProbeLost:
        state_ = SessionState::Error;
        break;
    case dal::TargetEvent::Type::kHalted:
    case dal::TargetEvent::Type::kBreakpointHit:
        state_ = SessionState::Halted;
        if (event.pc != 0) pc_ = event.pc;
        break;
    case dal::TargetEvent::Type::kResumed: state_ = SessionState::Running; break;
    case dal::TargetEvent::Type::kError: state_ = SessionState::Error; break;
    case dal::TargetEvent::Type::kTraceOverflow: break;
    }
}

bool DebugSession::isAttached() const {
    SessionState current;
    {
        std::lock_guard lock(mutex_);
        current = state_;
    }
    return current != SessionState::Detached && current != SessionState::Connecting &&
           current != SessionState::Error && device_.IsConnected();
}

dal::Breakpoint::Kind DebugSession::toDalKind(BreakpointKind kind) {
    switch (kind) {
    case BreakpointKind::Software: return dal::Breakpoint::Kind::kSoftware;
    case BreakpointKind::Hardware: return dal::Breakpoint::Kind::kHardware;
    case BreakpointKind::ReadWatch: return dal::Breakpoint::Kind::kReadWatch;
    case BreakpointKind::WriteWatch: return dal::Breakpoint::Kind::kWriteWatch;
    }
    return dal::Breakpoint::Kind::kSoftware;
}

Status DebugSession::notAttached() {
    return Status::Fail(kErrTargetNotConnected, "Not attached");
}

} // namespace sixer::debug
