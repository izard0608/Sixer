// S2.3 验收：OpenOcdAdapter telnet 连接/命令 + DeviceController 门面（IMPLEMENTATION.md §4.2）。
// 当前仅覆盖未连接错误路径；telnet mock 已存在，连接/命令集成验收仍待补齐。

#include "core/dal/OpenOcdAdapter.h"
#include "core/dal/TargetConfig.h"

#include <chrono>
#include <cstdio>
#include <string>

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

using sixer::dal::OpenOcdAdapter;
using sixer::dal::TargetConfig;
using sixer::dal::TelnetResponse;
using sixer::dal::Breakpoint;

// ========================================================================
//  OpenOcdAdapter 单元测试（无 real OpenOCD）
// ========================================================================

static void test_adapter_default_disconnected() {
    TargetConfig cfg;
    cfg.telnet_port = 4444;
    cfg.connect_timeout = 100ms;

    OpenOcdAdapter adapter(cfg);
    CHECK(!adapter.IsConnected());
}

static void test_adapter_connect_timeout() {
    // 无 OpenOCD 监听 → connect 超时
    TargetConfig cfg;
    cfg.telnet_port = 14444; // 大概率无服务
    cfg.connect_timeout = 500ms;

    OpenOcdAdapter adapter(cfg);
    auto st = adapter.Connect();
    CHECK(!st.IsOk());
    // 应返回超时错误
    CHECK(st.GetError().code == sixer::kErrTimeout);
    CHECK(!adapter.IsConnected());
}

static void test_adapter_disconnect_when_not_connected_noop() {
    TargetConfig cfg;
    OpenOcdAdapter adapter(cfg);
    adapter.Disconnect(); // 不应崩溃
    CHECK(!adapter.IsConnected());
}

static void test_adapter_execute_command_when_disconnected() {
    TargetConfig cfg;
    OpenOcdAdapter adapter(cfg);
    auto r = adapter.ExecuteCommand("flash info");
    CHECK(!r.IsOk());
    CHECK(r.GetError().code == sixer::kErrTargetNotConnected);
}

static void test_adapter_control_and_data_api_require_connection() {
    TargetConfig cfg;
    OpenOcdAdapter adapter(cfg);

    CHECK(adapter.Halt().GetError().code == sixer::kErrTargetNotConnected);
    CHECK(adapter.Resume().GetError().code == sixer::kErrTargetNotConnected);
    CHECK(adapter.Step().GetError().code == sixer::kErrTargetNotConnected);
    CHECK(adapter.Reset(sixer::dal::ResetKind::kSoft).GetError().code ==
          sixer::kErrTargetNotConnected);
    CHECK(adapter.Reset(sixer::dal::ResetKind::kHard).GetError().code ==
          sixer::kErrTargetNotConnected);

    auto mem = adapter.ReadMemory(0x08000000, 4);
    CHECK(!mem.IsOk());
    CHECK(mem.GetError().code == sixer::kErrTargetNotConnected);

    CHECK(adapter.WriteMemory(0x08000000, nullptr, 0).GetError().code ==
          sixer::kErrTargetNotConnected);

    auto regs = adapter.ReadRegisters();
    CHECK(!regs.IsOk());
    CHECK(regs.GetError().code == sixer::kErrTargetNotConnected);

    CHECK(adapter.WriteRegister("pc", 0).GetError().code ==
          sixer::kErrTargetNotConnected);

    Breakpoint bp;
    bp.addr = 0x08000100;
    CHECK(adapter.SetBreakpoint(bp).GetError().code == sixer::kErrTargetNotConnected);
    CHECK(adapter.ClearBreakpoint(bp).GetError().code == sixer::kErrTargetNotConnected);
}

static void test_adapter_set_event_sink() {
    TargetConfig cfg;
    OpenOcdAdapter adapter(cfg);

    bool called = false;
    adapter.SetEventSink([&](const sixer::dal::TargetEvent&) {
        called = true;
    });
    // SetEventSink 不应崩溃
    CHECK(!called);

    // 清除回调
    adapter.SetEventSink({});
}

static void test_adapter_connect_twice_fails() {
    TargetConfig cfg;
    cfg.telnet_port = 14445;
    cfg.connect_timeout = 100ms;

    OpenOcdAdapter adapter(cfg);
    auto r1 = adapter.Connect();
    CHECK(!r1.IsOk()); // 超时

    // 状态仍为未连接，应允许重试
    auto r2 = adapter.Connect();
    CHECK(!r2.IsOk()); // 再次超时
}

static void test_adapter_connect_refused() {
    // 连到拒绝连接的端口（Windows 上 connect 到无监听端口会立即返回错误，
    // 非阻塞 connect + select 应快速失败）
    TargetConfig cfg;
    cfg.telnet_port = 14446;
    cfg.connect_timeout = 2000ms;

    OpenOcdAdapter adapter(cfg);
    auto st = adapter.Connect();
    // 预期失败（超时或连接拒绝）
    CHECK(!st.IsOk());
}

// ========================================================================
//  主入口
// ========================================================================

int main() {
    std::printf("--- OpenOcdAdapter 单元测试 (S2.3) ---\n");

    test_adapter_default_disconnected();
    test_adapter_connect_timeout();
    test_adapter_disconnect_when_not_connected_noop();
    test_adapter_execute_command_when_disconnected();
    test_adapter_control_and_data_api_require_connection();
    test_adapter_set_event_sink();
    test_adapter_connect_twice_fails();
    test_adapter_connect_refused();

    if (failures == 0) {
        std::printf("test_openocd_adapter: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_openocd_adapter: %d failure(s)\n", failures);
    return 1;
}
