// S2.5 验收：MockOpenOCD TCP server — 启动/命令响应/注入/停止（IMPLEMENTATION.md §4.2）。

// WinSock2 须在 windows.h 之前
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#endif

#include "tests/mocks/openocd/MockOpenOCD.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

using namespace std::chrono_literals;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

// ========================================================================
//  TCP helper：连接到 mock，发送一行，读取直到 prompt
// ========================================================================

struct TestClient {
    SOCKET sock = INVALID_SOCKET;

    bool Connect(uint16_t port, int timeoutMs = 2000) {
        sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sock == INVALID_SOCKET) return false;

        // 设置非阻塞 + select 超时
        u_long mode = 1;
        ioctlsocket(sock, FIONBIO, &mode);

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));

        fd_set writeSet;
        FD_ZERO(&writeSet);
        FD_SET(sock, &writeSet);
        timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};

        int rc = select(0, nullptr, &writeSet, nullptr, &tv);
        if (rc <= 0) {
            closesocket(sock);
            sock = INVALID_SOCKET;
            return false;
        }

        // 恢复阻塞
        mode = 0;
        ioctlsocket(sock, FIONBIO, &mode);

        // 设置 recv 超时
        DWORD rcvTimeout = 2000;
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO,
                   reinterpret_cast<const char*>(&rcvTimeout), sizeof(rcvTimeout));

        // 排空初始 prompt
        DrainPrompt();
        return true;
    }

    void SendCmd(const std::string& cmd) {
        std::string data = cmd + "\n";
        send(sock, data.data(), static_cast<int>(data.size()), 0);
    }

    std::string ReadUntilPrompt() {
        std::string result;
        result.reserve(4096);
        char buf[512];

        auto deadline = std::chrono::steady_clock::now() + 3s;
        int idle = 0;

        while (std::chrono::steady_clock::now() < deadline) {
            fd_set readSet;
            FD_ZERO(&readSet);
            FD_SET(sock, &readSet);
            timeval tv{0, 200000};

            int rc = select(0, &readSet, nullptr, nullptr, &tv);
            if (rc == 0) {
                idle++;
                if (!result.empty() && idle >= 3) break;
                continue;
            }
            if (rc == SOCKET_ERROR) break;

            int n = recv(sock, buf, sizeof(buf) - 1, 0);
            if (n <= 0) break;

            buf[n] = '\0';
            result.append(buf, static_cast<size_t>(n));
            idle = 0;

            // 检测 prompt "> "
            if (result.size() >= 2) {
                auto lastNL = result.rfind('\n');
                size_t ls = (lastNL == std::string::npos) ? 0 : lastNL + 1;
                if (ls < result.size() && result[ls] == '>') break;
            }
        }
        return result;
    }

    void DrainPrompt() {
        char buf[16];
        timeval tv{0, 100000};
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(sock, &readSet);
        while (select(0, &readSet, nullptr, nullptr, &tv) > 0) {
            recv(sock, buf, sizeof(buf), 0);
            FD_ZERO(&readSet);
            FD_SET(sock, &readSet);
            tv = {0, 100000};
        }
    }

    void Disconnect() {
        if (sock != INVALID_SOCKET) {
            closesocket(sock);
            sock = INVALID_SOCKET;
        }
    }

    ~TestClient() { Disconnect(); }
};

// ========================================================================
//  WinSock 全局初始化
// ========================================================================
struct WSARaii {
    WSARaii() { WSADATA wsa{}; WSAStartup(MAKEWORD(2, 2), &wsa); }
    ~WSARaii() { WSACleanup(); }
};
static WSARaii g_wsa_test;

// ========================================================================
//  测试
// ========================================================================

static void test_start_stop() {
    sixer::testing::MockOpenOCD mock;
    CHECK(!mock.IsRunning());

    bool ok = mock.Start(15555);
    CHECK(ok);
    CHECK(mock.IsRunning());

    mock.Stop();
    CHECK(!mock.IsRunning());
}

static void test_start_twice_idempotent() {
    sixer::testing::MockOpenOCD mock;
    CHECK(mock.Start(15556));
    CHECK(mock.Start(15556)); // 重复 start 幂等
    CHECK(mock.IsRunning());
    mock.Stop();
}

static void test_stop_when_not_running_noop() {
    sixer::testing::MockOpenOCD mock;
    mock.Stop(); // 不应崩溃
    CHECK(!mock.IsRunning());
}

static void test_flash_info() {
    sixer::testing::MockOpenOCD mock;
    CHECK(mock.Start(15557));

    TestClient client;
    CHECK(client.Connect(15557));

    client.SendCmd("flash info");
    std::string resp = client.ReadUntilPrompt();

    CHECK(resp.find("stm32f1x") != std::string::npos);
    CHECK(resp.find("0x08000000") != std::string::npos);

    client.Disconnect();
    mock.Stop();
}

static void test_halt() {
    sixer::testing::MockOpenOCD mock;
    CHECK(mock.Start(15558));

    TestClient client;
    CHECK(client.Connect(15558));

    client.SendCmd("halt");
    std::string resp = client.ReadUntilPrompt();

    CHECK(resp.find("halted due to debug-request") != std::string::npos);
    CHECK(resp.find("pc: 0x08000456") != std::string::npos);

    client.Disconnect();
    mock.Stop();
}

static void test_program() {
    sixer::testing::MockOpenOCD mock;
    CHECK(mock.Start(15559));

    TestClient client;
    CHECK(client.Connect(15559));

    client.SendCmd("program");
    std::string resp = client.ReadUntilPrompt();

    CHECK(resp.find("Programming Started") != std::string::npos);
    CHECK(resp.find("Verified OK") != std::string::npos);

    client.Disconnect();
    mock.Stop();
}

static void test_program_with_file_parameter() {
    // "program fail.elf" → golden 中 program_fail 响应
    sixer::testing::MockOpenOCD mock;
    CHECK(mock.Start(15560));

    TestClient client;
    CHECK(client.Connect(15560));

    client.SendCmd("program fail.elf");
    std::string resp = client.ReadUntilPrompt();

    CHECK(resp.find("couldn't open file") != std::string::npos);

    client.Disconnect();
    mock.Stop();
}

static void test_unknown_command() {
    sixer::testing::MockOpenOCD mock;
    CHECK(mock.Start(15561));

    TestClient client;
    CHECK(client.Connect(15561));

    client.SendCmd("gobbledygook");
    std::string resp = client.ReadUntilPrompt();

    CHECK(resp.find("invalid command") != std::string::npos);

    client.Disconnect();
    mock.Stop();
}

static void test_inject_delay() {
    sixer::testing::MockOpenOCD mock;
    CHECK(mock.Start(15562));

    TestClient client;
    CHECK(client.Connect(15562));

    // 注入 500ms 延迟
    client.SendCmd("INJECT_DELAY:500");
    client.ReadUntilPrompt(); // 消耗 prompt

    // 下一条命令应有延迟
    auto t0 = std::chrono::steady_clock::now();
    client.SendCmd("halt");
    client.ReadUntilPrompt();
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0);

    CHECK(elapsed.count() >= 400); // 允许 100ms 容差

    // 延迟仅一次生效
    t0 = std::chrono::steady_clock::now();
    client.SendCmd("halt");
    client.ReadUntilPrompt();
    elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0);

    CHECK(elapsed.count() < 200); // 第二次应无延迟

    client.Disconnect();
    mock.Stop();
}

static void test_multiple_commands() {
    sixer::testing::MockOpenOCD mock;
    CHECK(mock.Start(15563));

    TestClient client;
    CHECK(client.Connect(15563));

    // 多命令往返
    client.SendCmd("flash info");
    auto r1 = client.ReadUntilPrompt();
    CHECK(r1.find("stm32f1x") != std::string::npos);

    client.SendCmd("halt");
    auto r2 = client.ReadUntilPrompt();
    CHECK(r2.find("halted") != std::string::npos);

    client.SendCmd("reset halt");
    auto r3 = client.ReadUntilPrompt();
    CHECK(r3.find("pc: 0x08000000") != std::string::npos);

    client.Disconnect();
    mock.Stop();
}

static void test_destructor_stops() {
    // 作用域结束时析构自动 Stop()
    {
        sixer::testing::MockOpenOCD mock;
        CHECK(mock.Start(15564));
        CHECK(mock.IsRunning());
    }
    // 析构后端口应释放，可立即重用
    sixer::testing::MockOpenOCD mock2;
    CHECK(mock2.Start(15564));
    mock2.Stop();
}

// ========================================================================
//  主入口
// ========================================================================

int main() {
    std::printf("--- MockOpenOCD 单元测试 (S2.5) ---\n");

    test_start_stop();
    test_start_twice_idempotent();
    test_stop_when_not_running_noop();
    test_flash_info();
    test_halt();
    test_program();
    test_program_with_file_parameter();
    test_unknown_command();
    test_inject_delay();
    test_multiple_commands();
    test_destructor_stops();

    if (failures == 0) {
        std::printf("test_mock_openocd: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_mock_openocd: %d failure(s)\n", failures);
    return 1;
}
