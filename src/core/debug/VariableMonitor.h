#pragma once

#include <map>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/debug/DebugSession.h"
#include "core/debug/ElfVariableReader.h"

namespace sixer::debug {

struct VariableSnapshot {
    VariableInfo variable;
    std::vector<uint8_t> bytes;
    uint64_t unsignedValue = 0;
    bool hasUnsignedValue = false;
    std::string hexValue;
};

class VariableMonitor {
public:
    using SnapshotCallback =
        std::function<void(const Result<std::vector<VariableSnapshot>>&)>;

    explicit VariableMonitor(DebugSession& session) : session_(session) {}
    ~VariableMonitor();

    VariableMonitor(const VariableMonitor&) = delete;
    VariableMonitor& operator=(const VariableMonitor&) = delete;

    Status loadElf(const std::string& path);
    [[nodiscard]] std::vector<VariableInfo> listVariables() const;
    Status watch(const std::string& name);
    Status unwatch(const std::string& name);
    Result<std::vector<VariableSnapshot>> refresh();

    // Starts fixed-period polling. The callback is invoked after each poll.
    Status StartAutoRefresh(std::chrono::milliseconds interval, SnapshotCallback callback);
    void StopAutoRefresh();
    [[nodiscard]] bool IsAutoRefreshRunning() const;

private:
    void autoRefreshLoop();

    DebugSession& session_;
    mutable std::mutex mutex_;
    std::map<std::string, VariableInfo> variables_;
    std::vector<std::string> watched_;
    std::condition_variable refresh_cv_;
    std::thread refresh_thread_;
    std::chrono::milliseconds refresh_interval_{0};
    SnapshotCallback refresh_callback_;
    bool stop_refresh_ = false;
    bool refresh_running_ = false;
};

} // namespace sixer::debug
