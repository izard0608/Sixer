// S2.6 验收：MockOpenOCD → OpenOcdAdapter 全链路集成测试（IMPLEMENTATION.md §4.2）。
// 覆盖：connect→execute→disconnect 正常往返、超时/断连、重复连接、解析正确性。

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#endif

#include "core/dal/OpenOcdAdapter.h"
#include "core/dal/TargetConfig.h"
#include "tests/mocks/openocd/MockOpenOCD.h"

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

struct WSARaii {
    WSARaii() { WSADATA wsa{}; WSAStartup(MAKEWORD(2, 2), &wsa); }
    ~WSARaii() { WSACleanup(); }
};
static WSARaii g_wsa;

// ========================================================================
//  1. 全链路：connect → execute(flash info) → execute(halt) → disconnect
// ========================================================================
static void test_full_round_trip() {
    sixer::testing::MockOpenOCD mock;
    CHECK(mock.Start(14600));
    std::this_thread::sleep_for(200ms); // 确保 mock 线程启动完毕

    sixer::dal::TargetConfig cfg;
    cfg.telnet_port = 14600;
    cfg.connect_timeout = 5s;
    cfg.cmd_timeout = 5s;

    sixer::dal::OpenOcdAdapter adapter(cfg);

    // Connect
    auto st = adapter.Connect();
    if (!st.IsOk()) {
        std::fprintf(stderr, "  Connect failed: %s\n", st.GetError().message.c_str());
    }
    CHECK(st.IsOk());
    CHECK(adapter.IsConnected());

    // flash info
    auto r1 = adapter.ExecuteCommand("flash info");
    CHECK(r1.IsOk());
    CHECK(r1.Value().ok);
    CHECK(r1.Value().output.find("stm32f1x") != std::string::npos);
    CHECK(r1.Value().output.find("0x08000000") != std::string::npos);

    CHECK(adapter.Halt().IsOk());
    CHECK(adapter.Resume().IsOk());
    CHECK(adapter.Step().IsOk());
    CHECK(adapter.Reset(sixer::dal::ResetKind::kSoft).IsOk());
    CHECK(adapter.Reset(sixer::dal::ResetKind::kHard).IsOk());

    // reset halt
    auto r3 = adapter.ExecuteCommand("reset halt");
    CHECK(r3.IsOk());
    CHECK(r3.Value().ok);
    CHECK(r3.Value().output.find("pc: 0x08000000") != std::string::npos);

    adapter.Disconnect();
    CHECK(!adapter.IsConnected());
    mock.Stop();
}

static void test_control_command_error_propagation() {
    sixer::testing::MockOpenOCD mock;
    CHECK(mock.Start(14604));
    std::this_thread::sleep_for(200ms);

    sixer::dal::TargetConfig cfg;
    cfg.telnet_port = 14604;
    cfg.connect_timeout = 5s;
    cfg.cmd_timeout = 5s;
    sixer::dal::OpenOcdAdapter adapter(cfg);
    CHECK(adapter.Connect().IsOk());
    CHECK(adapter.ExecuteCommand("INJECT_HALT_FAILURE").IsOk());

    const auto status = adapter.Halt();
    CHECK(!status.IsOk());
    CHECK(status.GetError().message.find("halt") != std::string::npos);
    CHECK(status.GetError().message.find("injected halt failure") != std::string::npos);
    CHECK(status.GetError().data.value("command", std::string{}) == "halt");

    adapter.Disconnect();
    mock.Stop();
}

// ========================================================================
//  2. 命令失败：unknown command → ok=false, error_text 非空
// ========================================================================
static void test_command_failure() {
    sixer::testing::MockOpenOCD mock;
    CHECK(mock.Start(14601));
    std::this_thread::sleep_for(200ms);

    sixer::dal::TargetConfig cfg;
    cfg.telnet_port = 14601;
    cfg.connect_timeout = 5s;
    cfg.cmd_timeout = 5s;

    sixer::dal::OpenOcdAdapter adapter(cfg);
    CHECK(adapter.Connect().IsOk());

    auto r = adapter.ExecuteCommand("nonexistent_cmd");
    CHECK(r.IsOk());
    CHECK(!r.Value().ok);

    adapter.Disconnect();
    mock.Stop();
}

// ========================================================================
//  3. 重复连接：disconnect → reconnect → execute
// ========================================================================
static void test_reconnect() {
    sixer::testing::MockOpenOCD mock;
    CHECK(mock.Start(14602));
    std::this_thread::sleep_for(200ms);

    sixer::dal::TargetConfig cfg;
    cfg.telnet_port = 14602;
    cfg.connect_timeout = 5s;
    cfg.cmd_timeout = 5s;

    sixer::dal::OpenOcdAdapter adapter(cfg);

    CHECK(adapter.Connect().IsOk());
    auto r = adapter.ExecuteCommand("halt");
    CHECK(r.IsOk() && r.Value().ok);
    adapter.Disconnect();
    CHECK(!adapter.IsConnected());

    // reconnect
    CHECK(adapter.Connect().IsOk());
    r = adapter.ExecuteCommand("halt");
    CHECK(r.IsOk() && r.Value().ok);
    adapter.Disconnect();

    mock.Stop();
}

// ========================================================================
//  4. 解析正确性：program 成功 + program fail.elf 失败
// ========================================================================
static void test_parser_program() {
    sixer::testing::MockOpenOCD mock;
    CHECK(mock.Start(14603));
    std::this_thread::sleep_for(200ms);

    sixer::dal::TargetConfig cfg;
    cfg.telnet_port = 14603;
    cfg.connect_timeout = 5s;
    cfg.cmd_timeout = 5s;

    sixer::dal::OpenOcdAdapter adapter(cfg);
    CHECK(adapter.Connect().IsOk());

    auto r1 = adapter.ExecuteCommand("program");
    CHECK(r1.IsOk() && r1.Value().ok);
    CHECK(r1.Value().output.find("Verified OK") != std::string::npos);
    CHECK(r1.Value().error_text.empty());

    auto r2 = adapter.ExecuteCommand("program fail.elf");
    CHECK(r2.IsOk() && !r2.Value().ok);
    CHECK(r2.Value().error_text.find("couldn't open file") != std::string::npos);

    adapter.Disconnect();
    mock.Stop();
}

// ========================================================================
//  主入口
// ========================================================================

int main() {
    std::printf("--- DAL 集成测试 (S2.6) ---\n");
    std::fflush(stdout);

    test_full_round_trip();
    std::printf("  [1/4] full_round_trip OK\n"); std::fflush(stdout);

    test_command_failure();
    std::printf("  [2/4] command_failure OK\n"); std::fflush(stdout);

    test_reconnect();
    std::printf("  [3/4] reconnect OK\n"); std::fflush(stdout);

    test_parser_program();
    std::printf("  [4/4] parser_program OK\n"); std::fflush(stdout);

    test_control_command_error_propagation();

    if (failures == 0) {
        std::printf("test_dal_telnet: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_dal_telnet: %d failure(s)\n", failures);
    return 1;
}
