// S2.3 验收：DeviceController 门面 — Connect/Disconnect/事件/独占锁（IMPLEMENTATION.md §4.2）。

#include "core/dal/DeviceController.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "core/util/ErrorCodes.h"

using namespace std::chrono_literals;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

using sixer::dal::DeviceController;
using sixer::dal::TargetConfig;
using sixer::dal::TargetEvent;

// ========================================================================
//  DeviceController 单元测试（无 real OpenOCD）
// ========================================================================

static void test_default_disconnected() {
    DeviceController dev;
    CHECK(!dev.IsConnected());
}

static void test_connect_empty_executable_fails() {
    TargetConfig cfg;
    cfg.executable = "";

    DeviceController dev;
    auto st = dev.Connect(cfg);
    CHECK(!st.IsOk());
    CHECK(st.GetError().code == sixer::kErrOpenocdStart);
    CHECK(!dev.IsConnected());
}

static void test_connect_invalid_executable_fails() {
    TargetConfig cfg;
    cfg.executable = "nonexistent_openocd_xyz.exe";
    cfg.connect_timeout = 500ms;

    DeviceController dev;
    auto st = dev.Connect(cfg);
    CHECK(!st.IsOk());
    // CreateProcess 失败或超时
    CHECK(!dev.IsConnected());
}

static void test_disconnect_when_not_connected_noop() {
    DeviceController dev;
    dev.Disconnect(); // 不应崩溃
    CHECK(!dev.IsConnected());
}

static void test_execute_command_when_disconnected() {
    DeviceController dev;
    auto r = dev.ExecuteCommand("flash info");
    CHECK(!r.IsOk());
    CHECK(r.GetError().code == sixer::kErrTargetNotConnected);
}

static void test_debug_channel_stub_when_disconnected() {
    DeviceController dev;

    CHECK(dev.Halt().GetError().code == sixer::kErrTargetNotConnected);
    CHECK(dev.Resume().GetError().code == sixer::kErrTargetNotConnected);
    CHECK(dev.Step().GetError().code == sixer::kErrTargetNotConnected);
    CHECK(dev.Reset(sixer::dal::ResetKind::kSoft).GetError().code ==
          sixer::kErrTargetNotConnected);

    auto mem = dev.ReadMemory(0x08000000, 4);
    CHECK(!mem.IsOk());
    CHECK(mem.GetError().code == sixer::kErrTargetNotConnected);

    CHECK(dev.WriteMemory(0x08000000, {}).GetError().code ==
          sixer::kErrTargetNotConnected);

    auto regs = dev.ReadRegisters();
    CHECK(!regs.IsOk());
    CHECK(regs.GetError().code == sixer::kErrTargetNotConnected);

    CHECK(dev.WriteRegister("pc", 0).GetError().code ==
          sixer::kErrTargetNotConnected);

    sixer::dal::Breakpoint bp;
    bp.addr = 0x08000100;
    CHECK(dev.SetBreakpoint(bp).GetError().code == sixer::kErrTargetNotConnected);
    CHECK(dev.ClearBreakpoint(bp).GetError().code ==
          sixer::kErrTargetNotConnected);
}

static void test_event_subscribe() {
    DeviceController dev;

    int count = 0;
    auto sid = dev.OnEvent([&](const TargetEvent&) {
        ++count;
    });
    // 订阅应返回非零 ID
    CHECK(sid != 0);
    // 暂无事件触发
    CHECK(count == 0);
}

static void test_acquire_exclusive_basic() {
    DeviceController dev;

    // try_lock 应立即成功（无竞争）
    auto lock = dev.AcquireExclusive(0ms);
    CHECK(lock.owns_lock());

    // 解锁
    lock.unlock();
    CHECK(!lock.owns_lock());

    // 重新获取
    auto lock2 = dev.AcquireExclusive(100ms);
    CHECK(lock2.owns_lock());
}

static void test_acquire_exclusive_contention() {
    DeviceController dev;

    // 持有锁
    auto lock1 = dev.AcquireExclusive(100ms);
    CHECK(lock1.owns_lock());

    // 从另一线程尝试获取 → 应超时
    bool gotLock = false;
    std::thread t([&]() {
        auto lock2 = dev.AcquireExclusive(100ms);
        gotLock = lock2.owns_lock();
    });
    t.join();

    CHECK(!gotLock); // 锁已被持有，另一线程应超时失败
}

static void test_double_connect_same_instance() {
    TargetConfig cfg;
    cfg.executable = "cmd";
    cfg.openocd_args = {"/c", "ping -n 3 127.0.0.1 > nul"};
    cfg.connect_timeout = 300ms;

    DeviceController dev;
    auto r1 = dev.Connect(cfg);
    // 预期失败（ping 不监听 telnet 端口）
    if (r1.IsOk()) {
        // 罕见：端口意外可用
        dev.Disconnect();
        return;
    }

    // 状态应还原，允许重试
    // 但 Disconnect 后可以再次 Connect
    dev.Disconnect();

    auto r3 = dev.Connect(cfg);
    // 应再次失败
    CHECK(!r3.IsOk());
}

// ========================================================================
//  主入口
// ========================================================================

int main() {
    std::printf("--- DeviceController 单元测试 (S2.3) ---\n");

    test_default_disconnected();
    test_connect_empty_executable_fails();
    test_connect_invalid_executable_fails();
    test_disconnect_when_not_connected_noop();
    test_execute_command_when_disconnected();
    test_debug_channel_stub_when_disconnected();
    test_event_subscribe();
    test_acquire_exclusive_basic();
    test_acquire_exclusive_contention();
    test_double_connect_same_instance();

    if (failures == 0) {
        std::printf("test_device_controller: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_device_controller: %d failure(s)\n", failures);
    return 1;
}
