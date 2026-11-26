#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include "core/debug/DebugSession.h"
#include "core/debug/VariableMonitor.h"

namespace {

std::atomic_bool stop_requested{false};

void onSignal(int) { stop_requested.store(true, std::memory_order_relaxed); }

void usage(const char* program) {
    std::cerr << "Usage: " << program
              << " --openocd <path> --elf <path> --var <name> [--var <name> ...]"
                 " [--config <file>] [--interval-ms <n>] [--telnet-port <n>] [--gdb-port <n>]\n";
}

bool value(const std::vector<std::string>& args, size_t& i, const char* name,
           std::string& output) {
    if (args[i] != name || i + 1 >= args.size()) return false;
    output = args[++i];
    return true;
}

template <typename T>
bool number(const std::string& text, T minimum, T maximum, T& output) {
    if (text.empty()) return false;
    T parsed{};
    const auto* begin = text.data();
    const auto* end = begin + text.size();
    const auto result = std::from_chars(begin, end, parsed);
    if (result.ec != std::errc{} || result.ptr != end || parsed < minimum || parsed > maximum)
        return false;
    output = parsed;
    return true;
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    std::string openocd;
    std::string elf;
    std::vector<std::string> variables;
    std::vector<std::string> openocd_configs;
    uint32_t interval_ms = 250;
    uint16_t telnet_port = 4444;
    uint16_t gdb_port = 3333;

    for (size_t i = 0; i < args.size(); ++i) {
        std::string text;
        if (args[i] == "--help" || args[i] == "-h") {
            usage(argv[0]);
            return 0;
        } else if (value(args, i, "--openocd", text)) {
            openocd = text;
        } else if (value(args, i, "--elf", text)) {
            elf = text;
        } else if (value(args, i, "--var", text)) {
            variables.push_back(text);
        } else if (value(args, i, "--config", text)) {
            openocd_configs.push_back(text);
        } else if (value(args, i, "--interval-ms", text)) {
            if (!number(text, uint32_t{1}, std::numeric_limits<uint32_t>::max(), interval_ms)) {
                usage(argv[0]);
                return 2;
            }
        } else if (value(args, i, "--telnet-port", text)) {
            if (!number(text, uint16_t{1}, std::numeric_limits<uint16_t>::max(), telnet_port)) {
                usage(argv[0]);
                return 2;
            }
        } else if (value(args, i, "--gdb-port", text)) {
            if (!number(text, uint16_t{1}, std::numeric_limits<uint16_t>::max(), gdb_port)) {
                usage(argv[0]);
                return 2;
            }
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    if (openocd.empty() || elf.empty() || variables.empty()) {
        usage(argv[0]);
        return 2;
    }

    sixer::dal::TargetConfig config;
    config.executable = openocd;
    config.telnet_port = telnet_port;
    config.gdb_port = gdb_port;
    for (const auto& file : openocd_configs) {
        config.openocd_args.push_back("-f");
        config.openocd_args.push_back(file);
    }

    sixer::debug::DebugSession session;
    if (auto status = session.attach(config); !status) {
        std::cerr << "attach failed: " << status.GetError().message << "\n";
        return 1;
    }

    sixer::debug::VariableMonitor monitor(session);
    if (auto status = monitor.loadElf(elf); !status) {
        std::cerr << "ELF load failed: " << status.GetError().message << "\n";
        return 1;
    }
    for (const auto& name : variables) {
        if (auto status = monitor.watch(name); !status) {
            std::cerr << "watch failed for " << name << ": "
                      << status.GetError().message << "\n";
            return 1;
        }
    }

    const auto printSnapshots = [](const sixer::Result<std::vector<sixer::debug::VariableSnapshot>>& result) {
        if (!result) {
            std::cerr << "refresh failed: " << result.GetError().message << "\n";
            return;
        }
        for (const auto& snapshot : result.Value()) {
            std::cout << snapshot.variable.name << " @ 0x" << std::hex
                      << snapshot.variable.address << std::dec << " = ";
            if (snapshot.hasUnsignedValue) std::cout << snapshot.unsignedValue;
            else std::cout << "0x" << snapshot.hexValue;
            std::cout << "\n";
        }
        std::cout << std::flush;
    };

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    while (!stop_requested.load(std::memory_order_relaxed)) {
        printSnapshots(monitor.refresh());
        for (uint32_t elapsed = 0;
             elapsed < interval_ms && !stop_requested.load(std::memory_order_relaxed);
             elapsed += 25) {
            std::this_thread::sleep_for(std::chrono::milliseconds(
                std::min<uint32_t>(25, interval_ms - elapsed)));
        }
    }
    return 0;
}
