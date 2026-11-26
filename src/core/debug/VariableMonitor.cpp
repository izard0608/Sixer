#include "VariableMonitor.h"

#include <algorithm>
#include <utility>

#include "core/util/ErrorCodes.h"

namespace sixer::debug {

VariableMonitor::~VariableMonitor() { StopAutoRefresh(); }

Status VariableMonitor::loadElf(const std::string& path) {
    auto parsed = ElfVariableReader::Read(path);
    if (!parsed) return Status::Fail(parsed.GetError());

    std::map<std::string, VariableInfo> variables;
    for (auto& variable : parsed.TakeValue())
        variables.try_emplace(variable.name, std::move(variable));

    std::lock_guard lock(mutex_);
    variables_ = std::move(variables);
    watched_.clear();
    return Status::Ok();
}

std::vector<VariableInfo> VariableMonitor::listVariables() const {
    std::lock_guard lock(mutex_);
    std::vector<VariableInfo> result;
    result.reserve(variables_.size());
    for (const auto& [name, variable] : variables_) {
        (void)name;
        result.push_back(variable);
    }
    return result;
}

Status VariableMonitor::watch(const std::string& name) {
    std::lock_guard lock(mutex_);
    const auto it = variables_.find(name);
    if (it == variables_.end())
        return Status::Fail(kErrInvalidParams, "Unknown variable", {{"name", name}});
    if (it->second.size > 4096)
        return Status::Fail(kErrInvalidParams, "Variable exceeds monitor size limit", {{"name", name}});
    if (std::find(watched_.begin(), watched_.end(), name) == watched_.end())
        watched_.push_back(name);
    return Status::Ok();
}

Status VariableMonitor::unwatch(const std::string& name) {
    std::lock_guard lock(mutex_);
    const auto it = std::find(watched_.begin(), watched_.end(), name);
    if (it == watched_.end())
        return Status::Fail(kErrInvalidParams, "Variable is not watched", {{"name", name}});
    watched_.erase(it);
    return Status::Ok();
}

Result<std::vector<VariableSnapshot>> VariableMonitor::refresh() {
    std::vector<VariableInfo> watched_variables;
    {
        std::lock_guard lock(mutex_);
        if (watched_.empty())
            return Result<std::vector<VariableSnapshot>>::Fail(
                kErrInvalidParams, "No variables are being watched");
        watched_variables.reserve(watched_.size());
        for (const auto& name : watched_)
            watched_variables.push_back(variables_.at(name));
    }

    std::vector<VariableSnapshot> result;
    result.reserve(watched_variables.size());
    for (const auto& variable : watched_variables) {
        auto memory = session_.readMemory(variable.address, static_cast<size_t>(variable.size));
        if (!memory) return Result<std::vector<VariableSnapshot>>::Fail(memory.GetError());
        VariableSnapshot snapshot;
        snapshot.variable = variable;
        snapshot.bytes = memory.TakeValue();
        snapshot.hasUnsignedValue = snapshot.bytes.size() <= sizeof(uint64_t);
        for (size_t i = 0; i < snapshot.bytes.size(); ++i) {
            if (snapshot.hasUnsignedValue)
                snapshot.unsignedValue |= uint64_t{snapshot.bytes[i]} << (i * 8);
            constexpr char digits[] = "0123456789abcdef";
            snapshot.hexValue.push_back(digits[snapshot.bytes[i] >> 4]);
            snapshot.hexValue.push_back(digits[snapshot.bytes[i] & 0x0f]);
        }
        result.push_back(std::move(snapshot));
    }
    return Result<std::vector<VariableSnapshot>>::Ok(std::move(result));
}

Status VariableMonitor::StartAutoRefresh(
    std::chrono::milliseconds interval, SnapshotCallback callback) {
    if (interval.count() <= 0)
        return Status::Fail(kErrInvalidParams, "Refresh interval must be positive");
    std::lock_guard lock(mutex_);
    if (refresh_running_ || refresh_thread_.joinable())
        return Status::Fail(kErrTargetBusy, "Automatic refresh is already running");
    refresh_interval_ = interval;
    refresh_callback_ = std::move(callback);
    stop_refresh_ = false;
    refresh_running_ = true;
    refresh_thread_ = std::thread(&VariableMonitor::autoRefreshLoop, this);
    return Status::Ok();
}

void VariableMonitor::StopAutoRefresh() {
    {
        std::lock_guard lock(mutex_);
        if (!refresh_thread_.joinable() && !refresh_running_) return;
        stop_refresh_ = true;
    }
    refresh_cv_.notify_all();
    if (refresh_thread_.joinable() &&
        std::this_thread::get_id() != refresh_thread_.get_id())
        refresh_thread_.join();
}

bool VariableMonitor::IsAutoRefreshRunning() const {
    std::lock_guard lock(mutex_);
    return refresh_running_;
}

void VariableMonitor::autoRefreshLoop() {
    for (;;) {
        std::unique_lock lock(mutex_);
        const bool stopped = refresh_cv_.wait_for(
            lock, refresh_interval_, [this] { return stop_refresh_; });
        if (stopped) break;
        auto callback = refresh_callback_;
        lock.unlock();

        auto snapshot = refresh();
        if (callback) callback(snapshot);
    }
    {
        std::lock_guard lock(mutex_);
        refresh_running_ = false;
        refresh_callback_ = {};
    }
}

} // namespace sixer::debug
