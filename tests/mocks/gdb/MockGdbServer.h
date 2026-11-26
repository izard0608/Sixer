#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace sixer::testing {

class MockGdbServer final {
public:
    MockGdbServer();
    ~MockGdbServer();

    MockGdbServer(const MockGdbServer&) = delete;
    MockGdbServer& operator=(const MockGdbServer&) = delete;

    bool Start(uint16_t port);
    void Stop();
    bool IsRunning() const;

private:
    void AcceptLoop();
    void HandleClient(uintptr_t client);
    std::string HandlePacket(const std::string& payload);
    static std::string Packet(const std::string& payload);

    std::atomic<bool> running_{false};
    uintptr_t listener_ = static_cast<uintptr_t>(~0);
    std::thread accept_thread_;
    std::vector<std::thread> client_threads_;
    std::vector<uintptr_t> clients_;
    mutable std::mutex mutex_;
    std::vector<uint8_t> memory_;
    std::vector<uint32_t> registers_;
    std::vector<std::string> breakpoints_;
};

} // namespace sixer::testing
