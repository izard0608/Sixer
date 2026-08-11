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
    cfg_(std::move(cfg)) {}

OpenOcdAdapter::~OpenOcdAdapter() {
    Disconnect();
}

// ========================================================================
//  Connect
// ========================================================================

Status OpenOcdAdapter::Connect() {
    std::lock_guard lock(mutex_);

    if (sock_ != INVALID_SOCKET_VAL) {
        return Status::Fail(kErrOpenocdStart,
                           "Already connected (telnet port " +
                               std::to_string(cfg_.telnet_port) + ")");
    }

    SIXER_LOGI("dal", "Connecting to OpenOCD telnet on 127.0.0.1:{} "
               "(timeout={}ms)", cfg_.telnet_port, cfg_.connect_timeout.count());

    // ---- 创建 socket ----
    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) {
        int err = WSAGetLastError();
        SIXER_LOGE("dal", "socket() failed: {}", err);
        return Status::Fail(kErrOpenocdStart,
                           "socket() failed", {{"winsock_error", err}});
    }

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

    sock_ = AsHandle(sock);
    SIXER_LOGI("dal", "Telnet socket connected to 127.0.0.1:{}",
               cfg_.telnet_port);

    // ---- 排空 OpenOCD banner ----
    Status bannerStatus = DrainBanner();
    if (!bannerStatus) {
        SIXER_LOGW("dal", "Failed to drain OpenOCD banner: {}",
                   bannerStatus.GetError().message);
        // banner 读取失败不阻止继续使用（可能无 banner 或已就绪）
    }

    return Status::Ok();
}

// ========================================================================
//  Disconnect
// ========================================================================

void OpenOcdAdapter::Disconnect() {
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

    // 等待一小段时间让 banner 到达，然后用非阻塞读排空
    // ponytail: 100ms 初始等待 + 非阻塞读，直到无数据或看到 prompt
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // 临时设为非阻塞
    u_long mode = 1;
    ioctlsocket(sock, FIONBIO, &mode);

    char buf[256];
    int totalDrained = 0;

    for (;;) {
        int n = recv(sock, buf, sizeof(buf) - 1, 0);
        if (n == SOCKET_ERROR) {
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK)
                break; // 无更多数据
            // 其他错误忽略（banner 读取失败可容忍）
            break;
        }
        if (n == 0)
            break; // 连接已关闭（异常）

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

    // 恢复阻塞模式
    mode = 0;
    ioctlsocket(sock, FIONBIO, &mode);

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
//  调试通道 stub（S6 前统一返回 -6002）
// ========================================================================

Status OpenOcdAdapter::Halt() {
    return Status::Fail(kErrNotImplemented, "Halt: RDP not implemented (S6)");
}

Status OpenOcdAdapter::Resume() {
    return Status::Fail(kErrNotImplemented, "Resume: RDP not implemented (S6)");
}

Status OpenOcdAdapter::Step() {
    return Status::Fail(kErrNotImplemented, "Step: RDP not implemented (S6)");
}

Status OpenOcdAdapter::Reset(ResetKind /*t*/) {
    return Status::Fail(kErrNotImplemented, "Reset: RDP not implemented (S6)");
}

Result<std::vector<uint8_t>> OpenOcdAdapter::ReadMemory(uint64_t /*addr*/,
                                                        size_t /*len*/) {
    return Result<std::vector<uint8_t>>::Fail(kErrNotImplemented,
                                             "ReadMemory: RDP not implemented (S6)");
}

Status OpenOcdAdapter::WriteMemory(uint64_t /*addr*/, const uint8_t* /*data*/,
                                   size_t /*len*/) {
    return Status::Fail(kErrNotImplemented, "WriteMemory: RDP not implemented (S6)");
}

Result<RegisterBank> OpenOcdAdapter::ReadRegisters() {
    return Result<RegisterBank>::Fail(kErrNotImplemented,
                                     "ReadRegisters: RDP not implemented (S6)");
}

Status OpenOcdAdapter::WriteRegister(std::string_view /*name*/,
                                     uint64_t /*value*/) {
    return Status::Fail(kErrNotImplemented,
                       "WriteRegister: RDP not implemented (S6)");
}

Status OpenOcdAdapter::SetBreakpoint(const Breakpoint& /*bp*/) {
    return Status::Fail(kErrNotImplemented,
                       "SetBreakpoint: RDP not implemented (S6)");
}

Status OpenOcdAdapter::ClearBreakpoint(const Breakpoint& /*bp*/) {
    return Status::Fail(kErrNotImplemented,
                       "ClearBreakpoint: RDP not implemented (S6)");
}

} // namespace sixer::dal

#else  // !_WIN32
#error "OpenOcdAdapter: only Windows (Win32) is currently supported. Unix implementation TBD."
#endif
