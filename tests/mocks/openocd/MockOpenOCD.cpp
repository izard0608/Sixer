/// @file MockOpenOCD.cpp
/// @brief MockOpenOCD 实现 — WinSock TCP server + golden 响应分发。

#include "MockOpenOCD.h"

// ---------------------------------------------------------------------------
// Windows 平台实现
// ---------------------------------------------------------------------------
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <utility>

namespace sixer::testing {

// ========================================================================
//  WinSock 一次性初始化（进程级）
// ========================================================================
namespace {
    struct WinSockInit {
        WinSockInit() {
            WSADATA wsa{};
            ok_ = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
        }
        ~WinSockInit() {
            if (ok_) WSACleanup();
        }
        bool ok_ = false;
    };
    [[maybe_unused]] const WinSockInit g_wsa_mock;

    inline SOCKET AsSock(uintptr_t h) {
        return static_cast<SOCKET>(h);
    }
    inline uintptr_t AsHandle(SOCKET s) {
        return static_cast<uintptr_t>(s);
    }

    constexpr const char* kPrompt = "\r\n> ";
} // anonymous namespace

// ========================================================================
//  Golden 响应表（嵌入式常量，避免运行时文件依赖）
// ========================================================================
namespace {

    struct GoldenEntry {
        std::string_view command;
        std::string_view response; // 不含 prompt，由 LookupResponse 追加
    };

    const GoldenEntry kGoldenTable[] = {
        {"flash info",
         "#0 : stm32f1x at 0x08000000, size 0x00020000, buswidth 0, chipwidth 0\r\n"
         "\t#  0: 0x00000000, size 0x00000400, buswidth 0, chipwidth 0\r\n"
         "\t#  1: 0x00000400, size 0x00000400, buswidth 0, chipwidth 0\r\n"
         "\t#  2: 0x00000800, size 0x00000400, buswidth 0, chipwidth 0\r\n"},

        {"halt",
         "target halted due to debug-request, current mode: Thread\r\n"
         "xPSR: 0x01000000 pc: 0x08000456 msp: 0x20002000\r\n"},

        {"reset halt",
         "target halted due to debug-request, current mode: Thread\r\n"
         "xPSR: 0x01000000 pc: 0x08000000 msp: 0x20005000\r\n"},

        {"resume", "target running\r\n"},

        {"step",
         "target halted due to single-step, current mode: Thread\r\n"
         "xPSR: 0x01000000 pc: 0x08000458 msp: 0x20002000\r\n"},

        {"soft_reset_halt",
         "target halted due to debug-request, current mode: Thread\r\n"
         "xPSR: 0x01000000 pc: 0x08000000 msp: 0x20005000\r\n"},

        {"program",
         "target halted due to debug-request, current mode: Thread\r\n"
         "xPSR: 0x01000000 pc: 0x08001234 msp: 0x20001000\r\n"
         "** Programming Started **\r\n"
         "auto erase enabled\r\n"
         "wrote 131072 bytes from file build/demo.elf in 3.124563s (40.967 KiB/s)\r\n"
         "** Programming Finished **\r\n"
         "** Verify Started **\r\n"
         "verified 129844 bytes in 0.563241s (225.097 KiB/s)\r\n"
         "** Verified OK **\r\n"
         "shutdown command invoked\r\n"},

        {"program fail.elf",
         "target halted due to debug-request, current mode: Thread\r\n"
         "xPSR: 0x01000000 pc: 0x08001234 msp: 0x20001000\r\n"
         "** Programming Started **\r\n"
         "Error: couldn't open file build/demo.elf\r\n"},
    };

} // anonymous namespace

// ========================================================================
//  构造 / 析构
// ========================================================================

MockOpenOCD::MockOpenOCD() = default;

MockOpenOCD::~MockOpenOCD() {
    Stop();
}

// ========================================================================
//  Start — 启动 TCP listener
// ========================================================================

bool MockOpenOCD::Start(uint16_t port) {
    if (running_.load())
        return true; // 已在运行，幂等

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        std::fprintf(stderr, "MockOpenOCD: socket() failed: %d\n", WSAGetLastError());
        return false;
    }

    // 设置 SO_REUSEADDR，允许快速重启（避免 TIME_WAIT 占端口）
    int reuse = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        std::fprintf(stderr, "MockOpenOCD: bind() failed: %d\n", WSAGetLastError());
        closesocket(s);
        return false;
    }

    if (listen(s, 1) == SOCKET_ERROR) { // ponytail: backlog=1，单客户端够用
        std::fprintf(stderr, "MockOpenOCD: listen() failed: %d\n", WSAGetLastError());
        closesocket(s);
        return false;
    }

    port_ = port;
    listener_ = AsHandle(s);
    running_ = true;

    std::printf("MockOpenOCD: listening on 127.0.0.1:%d\n", port);
    accept_thread_ = std::thread(&MockOpenOCD::AcceptLoop, this);
    return true;
}

// ========================================================================
//  Stop — 停止服务器
// ========================================================================

void MockOpenOCD::Stop() {
    if (!running_.exchange(false))
        return; // 已停止

    // 关闭 listener 以唤醒 accept()
    SOCKET s = AsSock(listener_);
    if (s != INVALID_SOCKET) {
        closesocket(s);
        listener_ = INVALID_SOCKET_VAL;
    }

    // 等待 accept 线程退出
    if (accept_thread_.joinable())
        accept_thread_.join();

    // 等待所有客户端线程退出
    // ponytail: 简单 join，无超时；客户端线程会在 recv 失败后自行退出
    {
        std::lock_guard lock(mutex_);
        for (auto& t : client_threads_)
            if (t.joinable()) t.join();
        client_threads_.clear();
    }

    std::printf("MockOpenOCD: stopped\n");
}

// ========================================================================
//  IsRunning
// ========================================================================

bool MockOpenOCD::IsRunning() const {
    return running_.load();
}

// ========================================================================
//  AcceptLoop — 主 accept 线程
// ========================================================================

void MockOpenOCD::AcceptLoop() {
    SOCKET listener = AsSock(listener_);

    while (running_.load()) {
        sockaddr_in clientAddr{};
        int addrLen = sizeof(clientAddr);
        SOCKET client = accept(listener,
                               reinterpret_cast<sockaddr*>(&clientAddr),
                               &addrLen);
        if (client == INVALID_SOCKET) {
            if (running_.load())
                std::fprintf(stderr, "MockOpenOCD: accept() failed: %d\n",
                           WSAGetLastError());
            break; // listener 已关闭或其他错误
        }

        std::printf("MockOpenOCD: client connected\n");

        // 每个客户端在独立线程中处理
        std::thread t(&MockOpenOCD::HandleClient, this, AsHandle(client));
        {
            std::lock_guard lock(mutex_);
            client_threads_.push_back(std::move(t));
        }
    }
}

// ========================================================================
//  HandleClient — 单个客户端会话
// ========================================================================

void MockOpenOCD::HandleClient(uintptr_t clientSock) {
    SOCKET sock = AsSock(clientSock);
    char buf[1024];

    // 发送 prompt 表示就绪
    send(sock, kPrompt, static_cast<int>(std::strlen(kPrompt)), 0);

    // ponytail: 简单逐行读-响应循环；每个命令一行，不处理多行输入
    while (running_.load()) {
        // 读取一行
        int total = 0;
        bool gotLine = false;

        while (total < static_cast<int>(sizeof(buf)) - 1) {
            int n = recv(sock, buf + total, 1, 0);
            if (n <= 0) {
                // 客户端断开或错误
                if (n == 0)
                    std::printf("MockOpenOCD: client disconnected\n");
                else if (running_.load())
                    std::fprintf(stderr, "MockOpenOCD: recv error: %d\n",
                               WSAGetLastError());
                goto cleanup;
            }
            if (buf[total] == '\n') {
                buf[total] = '\0';
                gotLine = true;
                break;
            }
            if (buf[total] != '\r') // 跳过 \r
                total++;
        }

        if (!gotLine)
            break;

        // 去除尾部 \r（若存在）
        std::string_view cmd(buf, static_cast<size_t>(total));
        while (!cmd.empty() && cmd.back() == '\r')
            cmd.remove_suffix(1);

        // 空行 → 直接回 prompt
        if (cmd.empty()) {
            send(sock, kPrompt, static_cast<int>(std::strlen(kPrompt)), 0);
            continue;
        }

        // 特殊命令处理
        std::string cmdStr(cmd);
        if (cmdStr.rfind("INJECT_DELAY:", 0) == 0) {
            inject_delay_ms_ = std::stoi(cmdStr.substr(13));
            std::printf("MockOpenOCD: inject delay %d ms\n", inject_delay_ms_);
            send(sock, kPrompt, static_cast<int>(std::strlen(kPrompt)), 0);
            continue;
        }
        if (cmdStr == "INJECT_DISCONNECT") {
            std::printf("MockOpenOCD: inject disconnect\n");
            break;
        }
        if (cmdStr == "INJECT_CRASH") {
            // 模拟崩溃：直接关闭，不发送任何数据
            std::printf("MockOpenOCD: inject crash (close without response)\n");
            break;
        }
        if (cmdStr == "INJECT_HALT_FAILURE") {
            inject_halt_failure_ = true;
            send(sock, kPrompt, static_cast<int>(std::strlen(kPrompt)), 0);
            continue;
        }

        // 注入延迟（模拟慢速设备）
        if (inject_delay_ms_ > 0) {
            std::this_thread::sleep_for(
                std::chrono::milliseconds(inject_delay_ms_));
            inject_delay_ms_ = 0; // 单次生效
        }

        // 查找并发送响应
        std::string response;
        if (cmdStr == "halt" && inject_halt_failure_) {
            inject_halt_failure_ = false;
            response = "Error: injected halt failure\r\n" + std::string(kPrompt);
        } else {
            response = LookupResponse(cmdStr);
        }
        send(sock, response.data(), static_cast<int>(response.size()), 0);
    }

cleanup:
    closesocket(sock);
}

// ========================================================================
//  LookupResponse — 命令 → golden 输出映射
// ========================================================================

std::string MockOpenOCD::LookupResponse(std::string_view cmd) {
    // ponytail: 线性搜索。命令数 < 20 可接受；超过时换 unordered_map。
    for (const auto& entry : kGoldenTable) {
        if (cmd == entry.command)
            return std::string(entry.response) + kPrompt;
    }

    // 未识别命令
    std::printf("MockOpenOCD: unknown command '%.*s'\n",
                static_cast<int>(cmd.size()), cmd.data());
    return "Error: invalid command\r\n" + std::string(kPrompt);
}

} // namespace sixer::testing

#else  // !_WIN32
#error "MockOpenOCD: only Windows (Win32) is currently supported."
#endif
