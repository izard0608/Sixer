/// @file OpenOcdAdapter.cpp
/// @brief OpenOcdAdapter 实现 — WinSock telnet socket 连接/命令收发/响应读取。

#include "OpenOcdAdapter.h"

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

#include <thread>
#include <utility>

#include "core/util/ErrorCodes.h"
#include "core/util/Log.h"

namespace sixer::dal {

// ========================================================================
//  Socket RAII helper — closesocket on scope exit
// ========================================================================
namespace {
    // WinSock 初始化（与 OpenOcdProcess.cpp 中的重复，但各自独立，
    // Windows 对 WSAStartup/WSACleanup 做引用计数，多次调用无害）。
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
    [[maybe_unused]] const WinSockInit g_wsa; // 程序启动时初始化一次（仅副作用：WSAStartup）

    /// @brief 将 SocketHandle 转回 SOCKET。
    inline SOCKET AsSocket(SocketHandle h) {
        return static_cast<SOCKET>(static_cast<uintptr_t>(h));
    }

    /// @brief 将 SOCKET 存为 SocketHandle。
    inline SocketHandle AsHandle(SOCKET s) {
        return static_cast<SocketHandle>(static_cast<uintptr_t>(s));
    }
} // anonymous namespace

// ========================================================================
//  构造 / 析构
// ========================================================================

OpenOcdAdapter::OpenOcdAdapter(TargetConfig cfg) :
    cfg_(std::move(cfg)), gdb_(cfg_) {}

OpenOcdAdapter::~OpenOcdAdapter() {
    Disconnect();
}

// ========================================================================
//  Connect
// ========================================================================

Status OpenOcdAdapter::Connect() {
    // 局部 socket，全程在锁外操作，最终赋值给 sock_
    SOCKET sock = INVALID_SOCKET;

    {
        std::lock_guard lock(mutex_);

        if (sock_ != INVALID_SOCKET_VAL) {
            return Status::Fail(kErrOpenocdStart,
                               "Already connected (telnet port " +
                                   std::to_string(cfg_.telnet_port) + ")");
        }

        SIXER_LOGI("dal", "Connecting to OpenOCD telnet on 127.0.0.1:{} "
                   "(timeout={}ms)", cfg_.telnet_port, cfg_.connect_timeout.count());

        // ---- 创建 socket ----
        sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sock == INVALID_SOCKET) {
            int err = WSAGetLastError();
            SIXER_LOGE("dal", "socket() failed: {}", err);
            return Status::Fail(kErrOpenocdStart,
                               "socket() failed", {{"winsock_error", err}});
        }
    }
    // 锁已释放 — 后续 socket 操作在锁外执行

    // ---- 设置非阻塞，connect + select 控制超时 ----
    u_long mode = 1;
    ioctlsocket(sock, FIONBIO, &mode);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(cfg_.telnet_port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int rc = connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));

    if (rc == SOCKET_ERROR) {
        if (WSAGetLastError() != WSAEWOULDBLOCK) {
            int err = WSAGetLastError();
            SIXER_LOGE("dal", "connect() failed: {}", err);
            closesocket(sock);
            return Status::Fail(kErrOpenocdStart,
                               "connect() failed", {{"winsock_error", err}});
        }

        // 非阻塞 connect 进行中，select 等待可写
        fd_set writeSet;
        FD_ZERO(&writeSet);
        FD_SET(sock, &writeSet);

        auto deadline = std::chrono::steady_clock::now() + cfg_.connect_timeout;
        auto remaining = cfg_.connect_timeout;

        while (remaining.count() > 0) {
            auto secs = std::chrono::duration_cast<std::chrono::seconds>(remaining);
            auto usecs = std::chrono::duration_cast<std::chrono::microseconds>(
                remaining - secs);

            timeval tv{};
            tv.tv_sec = static_cast<long>(secs.count());
            tv.tv_usec = static_cast<long>(usecs.count());

            rc = select(0, nullptr, &writeSet, nullptr, &tv);
            if (rc > 0)
                break; // socket 可写
            if (rc == SOCKET_ERROR) {
                int err = WSAGetLastError();
                SIXER_LOGE("dal", "select() during connect failed: {}", err);
                closesocket(sock);
                return Status::Fail(kErrTimeout,
                                   "select() failed during connect",
                                   {{"winsock_error", err}});
            }
            // rc == 0: 超时，检查是否超过 deadline
            remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
        }

        if (rc == 0) {
            SIXER_LOGE("dal", "Connect to 127.0.0.1:{} timed out",
                       cfg_.telnet_port);
            closesocket(sock);
            return Status::Fail(kErrTimeout,
                               "Connect to 127.0.0.1:" +
                                   std::to_string(cfg_.telnet_port) + " timed out");
        }

        // select 返回 writable 后验证 socket 无待处理错误
        int soErr = 0;
        int soLen = sizeof(soErr);
        getsockopt(sock, SOL_SOCKET, SO_ERROR,
                   reinterpret_cast<char*>(&soErr), &soLen);
        if (soErr != 0) {
            SIXER_LOGE("dal", "Connect failed (SO_ERROR={})", soErr);
            closesocket(sock);
            return Status::Fail(kErrOpenocdStart,
                               "connect failed", {{"so_error", soErr}});
        }
    }

    // ---- 恢复阻塞模式 ----
    mode = 0;
    ioctlsocket(sock, FIONBIO, &mode);

    // ---- 设置 recv 超时 ----
    const auto rcvTimeout = static_cast<DWORD>(cfg_.cmd_timeout.count());
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO,
               reinterpret_cast<const char*>(&rcvTimeout), sizeof(rcvTimeout));

    {
        std::lock_guard lock(mutex_);
        sock_ = AsHandle(sock);
    }
    SIXER_LOGI("dal", "Telnet socket connected to 127.0.0.1:{}",
               cfg_.telnet_port);

    // ---- 排空 OpenOCD banner（锁外操作，允许 select 期间不被阻塞）----
    Status bannerStatus = DrainBanner();
    if (!bannerStatus) {
        SIXER_LOGW("dal", "Failed to drain OpenOCD banner: {}",
                   bannerStatus.GetError().message);
    }

    return Status::Ok();
}

// ========================================================================
//  Disconnect
// ========================================================================

void OpenOcdAdapter::Disconnect() {
    gdb_.Disconnect();
    std::lock_guard lock(mutex_);
    CloseSocket();
}

// ========================================================================
//  IsConnected
// ========================================================================

bool OpenOcdAdapter::IsConnected() const {
    std::lock_guard lock(mutex_);
    return sock_ != INVALID_SOCKET_VAL;
}

// ========================================================================
//  ExecuteCommand
// ========================================================================

Result<TelnetResponse> OpenOcdAdapter::ExecuteCommand(const std::string& cmd) {
    SOCKET sock;
    {
        std::lock_guard lock(mutex_);
        sock = AsSocket(sock_);
    }
    // ponytail: sock 在锁外使用，存在 TOCTOU（Disconnect 可能并发 closesocket）。
    // 后果：send/recv 返回 WSAENOTSOCK → 映射为 kErrProbeLost，优雅降级。
    // 真并发安全需 IO 期间持锁或将 socket 操作串行化到单一线程。

    if (sock == INVALID_SOCKET) {
        return Result<TelnetResponse>::Fail(kErrTargetNotConnected,
                                           "Not connected to OpenOCD telnet");
    }

    SIXER_LOGD("dal", "Telnet command: {}", cmd);

    // 发送命令
    std::string fullCmd = cmd + "\n";
    int totalSent = 0;
    int remaining = static_cast<int>(fullCmd.size());

    while (remaining > 0) {
        int sent = send(sock, fullCmd.data() + totalSent, remaining, 0);
        if (sent == SOCKET_ERROR) {
            int err = WSAGetLastError();
            SIXER_LOGE("dal", "send() failed: {} (cmd: {})", err, cmd);
            return Result<TelnetResponse>::Fail(kErrProbeLost,
                                               "Telnet send failed",
                                               {{"winsock_error", err},
                                                {"command", cmd}});
        }
        if (sent == 0) {
            // 连接已关闭
            return Result<TelnetResponse>::Fail(
                kErrProbeLost, "Telnet connection closed during send",
                {{"command", cmd}});
        }
        totalSent += sent;
        remaining -= sent;
    }

    // 读取响应
    auto readResult = ReadUntilPrompt();
    if (!readResult) {
        return Result<TelnetResponse>::Fail(readResult.GetError());
    }

    // 经解析器结构化
    return TelnetOutputParser::Parse(readResult.Value());
}

// ========================================================================
//  SetEventSink
// ========================================================================

void OpenOcdAdapter::SetEventSink(std::function<void(const TargetEvent&)> sink) {
    std::lock_guard lock(mutex_);
    event_sink_ = std::move(sink);
}

// ========================================================================
//  SendLine — 单行发送
// ========================================================================

Status OpenOcdAdapter::SendLine(const std::string& line) const {
    SOCKET sock = AsSocket(sock_);
    // ponytail: 同上 TOCTOU，见 ExecuteCommand 注释。
    if (sock == INVALID_SOCKET)
        return Status::Fail(kErrTargetNotConnected, "Not connected");

    std::string data = line + "\n";
    if (send(sock, data.data(), static_cast<int>(data.size()), 0) == SOCKET_ERROR) {
        int err = WSAGetLastError();
        return Status::Fail(kErrProbeLost,
                           "send() failed", {{"winsock_error", err}});
    }
    return Status::Ok();
}

// ========================================================================
//  ReadUntilPrompt — 读取到 OpenOCD prompt 或超时
// ========================================================================

Result<std::string> OpenOcdAdapter::ReadUntilPrompt() const {
    SOCKET sock = AsSocket(sock_);
    // ponytail: 同上 TOCTOU，见 ExecuteCommand 注释。
    if (sock == INVALID_SOCKET)
        return Result<std::string>::Fail(kErrTargetNotConnected, "Not connected");

    std::string result;
    result.reserve(4096);

    char buf[1024];
    auto deadline = std::chrono::steady_clock::now() + cfg_.cmd_timeout;

    // ponytail: 简单 select+recv 循环。每次 select 200ms，有数据就读，
    // 读到 prompt 即返回；连续 3 次无数据视为响应结束（兜底）。
    int idleRounds = 0;

    while (std::chrono::steady_clock::now() < deadline) {
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(sock, &readSet);

        timeval tv{0, 200000}; // 200ms

        int rc = select(0, &readSet, nullptr, nullptr, &tv);

        if (rc == SOCKET_ERROR) {
            int err = WSAGetLastError();
            return Result<std::string>::Fail(
                kErrProbeLost, "select() failed during read",
                {{"winsock_error", err}});
        }

        if (rc == 0) {
            // 无数据
            idleRounds++;
            // 至少读过数据后，连续 3 次（600ms）无新数据视为响应结束
            if (!result.empty() && idleRounds >= 3)
                break;
            continue;
        }

        // 有数据可读
        int n = recv(sock, buf, sizeof(buf) - 1, 0);
        if (n == SOCKET_ERROR) {
            int err = WSAGetLastError();
            if (err == WSAETIMEDOUT) {
                // SO_RCVTIMEO 触发，视为响应结束
                if (!result.empty())
                    break;
                continue;
            }
            return Result<std::string>::Fail(
                kErrProbeLost, "recv() failed",
                {{"winsock_error", err}});
        }

        if (n == 0) {
            // 连接关闭
            if (result.empty())
                return Result<std::string>::Fail(
                    kErrProbeLost, "Telnet connection closed");
            break;
        }

        buf[n] = '\0';
        result.append(buf, static_cast<size_t>(n));
        idleRounds = 0;

        // 检测 prompt：行首为 '>' 表示 OpenOCD 已就绪。
        // rfind 定位最后一行行首，再判定首字符是否为 '>'。
        if (!result.empty()) {
            auto lastNL = result.rfind('\n');
            size_t lineStart = (lastNL == std::string::npos) ? 0 : lastNL + 1;
            if (lineStart < result.size() && result[lineStart] == '>')
                break;
        }
    }

    if (result.empty()) {
        return Result<std::string>::Fail(
            kErrTimeout, "No response from OpenOCD within " +
                             std::to_string(cfg_.cmd_timeout.count()) + "ms");
    }

    return Result<std::string>::Ok(std::move(result));
}

// ========================================================================
//  DrainBanner — 排空连接后的欢迎信息
// ========================================================================

Status OpenOcdAdapter::DrainBanner() const {
    SOCKET sock = AsSocket(sock_);
    if (sock == INVALID_SOCKET)
        return Status::Fail(kErrTargetNotConnected, "Not connected");

    // ponytail: 等 MockOpenOCD 线程启动并发送 prompt。200ms 足够绝大多数系统。
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    char buf[256];
    int totalDrained = 0;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);

    while (std::chrono::steady_clock::now() < deadline) {
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(sock, &readSet);

        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        timeval tv{};
        tv.tv_sec = static_cast<long>(remaining.count() / 1000);
        tv.tv_usec = static_cast<long>((remaining.count() % 1000) * 1000);

        int rc = select(0, &readSet, nullptr, nullptr, &tv);
        if (rc <= 0)
            break; // 超时或无数据

        int n = recv(sock, buf, sizeof(buf) - 1, 0);
        if (n <= 0)
            break; // 错误或连接关闭

        buf[n] = '\0';
        totalDrained += n;

        // 如果 banner 中已有 prompt '>'，说明可以开始收命令了
        std::string_view chunk(buf, static_cast<size_t>(n));
        if (chunk.find('\n') != std::string_view::npos) {
            auto lastLine = chunk.substr(chunk.rfind('\n') + 1);
            if (!lastLine.empty() && lastLine[0] == '>')
                break;
        }
    }

    SIXER_LOGD("dal", "Drained {} bytes of OpenOCD banner", totalDrained);
    return Status::Ok();
}

// ========================================================================
//  CloseSocket — 关闭 socket（幂等）
// ========================================================================

void OpenOcdAdapter::CloseSocket() {
    SOCKET sock = AsSocket(sock_);
    if (sock == INVALID_SOCKET)
        return;

    SIXER_LOGD("dal", "Closing telnet socket");

    // ponytail: 先置无效再清理 socket，缩小 TOCTOU 窗口。
    // 已捕获 sock 的并发 IO 调用在 closesocket 后收到 WSAENOTSOCK，
    // 上层错误处理将其映射为 kErrProbeLost，优雅降级。
    sock_ = INVALID_SOCKET_VAL;

    // 优雅关闭：shutdown(SD_SEND) 通知对端，再 close
    shutdown(sock, SD_SEND);
    // 排空对端可能发送的残留数据
    char drain[256];
    u_long mode = 1;
    ioctlsocket(sock, FIONBIO, &mode);
    timeval tv{0, 50000}; // 50ms
    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(sock, &readSet);
    while (select(0, &readSet, nullptr, nullptr, &tv) > 0)
        recv(sock, drain, sizeof(drain), 0);

    closesocket(sock);
}

// ========================================================================
//  基础执行控制（经 telnet 命令通道）
// ========================================================================

Status OpenOcdAdapter::ExecuteControlCommand(const std::string& command) {
    auto result = ExecuteCommand(command);
    if (!result.IsOk()) {
        auto error = result.GetError();
        error.message = command + ": " + error.message;
        error.data = Json{{"command", command}, {"cause", error.data}};
        return Status::Fail(std::move(error));
    }

    const auto& response = result.Value();
    if (!response.ok) {
        const std::string detail = response.error_text.empty()
                                       ? "OpenOCD rejected command"
                                       : response.error_text;
        return Status::Fail(response.code, command + ": " + detail,
                            Json{{"command", command}, {"output", response.output}});
    }
    return Status::Ok();
}

Status OpenOcdAdapter::Halt() {
    return ExecuteControlCommand("halt");
}

Status OpenOcdAdapter::Resume() {
    return ExecuteControlCommand("resume");
}

Status OpenOcdAdapter::Step() {
    return ExecuteControlCommand("step");
}

Status OpenOcdAdapter::Reset(const ResetKind t) {
    switch (t) {
    case ResetKind::kSoft:
        return ExecuteControlCommand("soft_reset_halt");
    case ResetKind::kHard:
        return ExecuteControlCommand("reset halt");
    }
    return Status::Fail(kErrAssertion, "Reset: unsupported reset kind");
}

Result<std::vector<uint8_t>> OpenOcdAdapter::ReadMemory(uint64_t addr,
                                                        size_t len) {
    if (!IsConnected())
        return Result<std::vector<uint8_t>>::Fail(kErrTargetNotConnected,
                                                   "ReadMemory: not connected");
    return gdb_.ReadMemory(addr, len);
}

Status OpenOcdAdapter::WriteMemory(uint64_t addr, const uint8_t* data,
                                   size_t len) {
    if (!IsConnected())
        return Status::Fail(kErrTargetNotConnected, "WriteMemory: not connected");
    return gdb_.WriteMemory(addr, data, len);
}

Result<RegisterBank> OpenOcdAdapter::ReadRegisters() {
    if (!IsConnected())
        return Result<RegisterBank>::Fail(kErrTargetNotConnected,
                                          "ReadRegisters: not connected");
    return gdb_.ReadRegisters();
}

Status OpenOcdAdapter::WriteRegister(std::string_view name, uint64_t value) {
    if (!IsConnected())
        return Status::Fail(kErrTargetNotConnected, "WriteRegister: not connected");
    return gdb_.WriteRegister(name, value);
}

Status OpenOcdAdapter::SetBreakpoint(const Breakpoint& bp) {
    if (!IsConnected())
        return Status::Fail(kErrTargetNotConnected, "SetBreakpoint: not connected");
    return gdb_.SetBreakpoint(bp);
}

Status OpenOcdAdapter::ClearBreakpoint(const Breakpoint& bp) {
    if (!IsConnected())
        return Status::Fail(kErrTargetNotConnected, "ClearBreakpoint: not connected");
    return gdb_.ClearBreakpoint(bp);
}

} // namespace sixer::dal

#else  // !_WIN32
#error "OpenOcdAdapter: only Windows (Win32) is currently supported. Unix implementation TBD."
#endif
