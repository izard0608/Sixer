#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "Breakpoint.h"
#include "RegisterBank.h"
#include "TargetConfig.h"
#include "core/util/Error.h"

namespace sixer::dal {

// Minimal GDB Remote Serial Protocol client used for debug data access.
class GdbRemoteClient final {
public:
    explicit GdbRemoteClient(TargetConfig cfg);
    ~GdbRemoteClient();

    GdbRemoteClient(const GdbRemoteClient&) = delete;
    GdbRemoteClient& operator=(const GdbRemoteClient&) = delete;

    Status Connect();
    void Disconnect();
    bool IsConnected() const;

    Result<std::vector<uint8_t>> ReadMemory(uint64_t addr, size_t len);
    Status WriteMemory(uint64_t addr, const uint8_t* data, size_t len);
    Result<RegisterBank> ReadRegisters();
    Status WriteRegister(std::string_view name, uint64_t value);
    Status SetBreakpoint(const Breakpoint& bp);
    Status ClearBreakpoint(const Breakpoint& bp);

private:
    Status ConnectLocked();
    Result<std::string> Request(std::string_view payload);
    Result<std::string> Exchange(std::string_view payload);
    Result<std::string> ReadPacket();
    Status SendAll(const std::string& bytes);
    void CloseSocket();

    TargetConfig cfg_;
    uintptr_t sock_ = static_cast<uintptr_t>(~0);
    mutable std::mutex mutex_;
};

} // namespace sixer::dal
