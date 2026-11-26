#pragma once
/// @file DebugSession.h
/// @brief Stateful debug workflow built on the DAL device controller.

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "core/dal/DeviceController.h"

namespace sixer::debug {

enum class StepMode { Into, Over, OutOf };
enum class BreakpointKind { Software, Hardware, ReadWatch, WriteWatch };
using BreakpointId = std::string;

struct Breakpoint {
    BreakpointId id;
    uint64_t addr = 0;
    BreakpointKind kind = BreakpointKind::Software;
    bool enabled = true;
    uint32_t hitCount = 0;
};

enum class SessionState { Detached, Connecting, Running, Halted, Stepping, Error };

class DebugSession {
public:
    DebugSession();
    ~DebugSession();

    DebugSession(const DebugSession&) = delete;
    DebugSession& operator=(const DebugSession&) = delete;

    Status attach(const dal::TargetConfig& config);
    Status detach();
    [[nodiscard]] SessionState state() const;
    [[nodiscard]] uint64_t pc() const;

    Result<dal::TelnetResponse> executeCommand(const std::string& command);

    Status run();
    Status halt();
    Status step(StepMode mode);

    Result<dal::RegisterBank> readRegisters();
    Status writeRegister(std::string_view name, uint64_t value);
    Result<std::vector<uint8_t>> readMemory(uint64_t addr, size_t len);
    Status writeMemory(uint64_t addr, const std::vector<uint8_t>& data);

    Result<BreakpointId> addBreakpoint(
        uint64_t addr, BreakpointKind kind = BreakpointKind::Software);
    Status removeBreakpoint(const BreakpointId& id);
    Result<std::vector<Breakpoint>> listBreakpoints();
    Status setBreakpointEnabled(const BreakpointId& id, bool enabled);

private:
    void onTargetEvent(const dal::TargetEvent& event);
    bool isAttached() const;
    static dal::Breakpoint::Kind toDalKind(BreakpointKind kind);
    static Status notAttached();

    mutable std::mutex mutex_;
    std::mutex operation_mutex_;
    dal::DeviceController device_;
    SessionState state_ = SessionState::Detached;
    uint64_t pc_ = 0;
    uint64_t next_breakpoint_id_ = 1;
    std::map<BreakpointId, Breakpoint> breakpoints_;
    util::SubscriptionId event_subscription_ = 0;
};

} // namespace sixer::debug
