/// @file OpenOcdProcess.cpp
/// @brief OpenOcdProcess 实现 — Windows CreateProcess / WinSock 端口探测 / 监控线程。

#include "OpenOcdProcess.h"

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

#include <cassert>
#include <cstring>
#include <sstream>
#include <utility>

#include "core/util/ErrorCodes.h"
#include "core/util/Log.h"

namespace sixer::dal {

// ========================================================================
//  RAII：WinSock 初始化（进程级一次）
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
    [[maybe_unused]] const WinSockInit g_wsa; // 程序启动时初始化一次（仅副作用：WSAStartup）

    /// @brief 关闭 socket（RAII helper）。
    struct SocketCloser {
        SOCKET s = INVALID_SOCKET;
        ~SocketCloser() { if (s != INVALID_SOCKET) closesocket(s); }
    };
} // anonymous namespace

// ========================================================================
//  构造 / 析构
// ========================================================================

OpenOcdProcess::OpenOcdProcess() = default;

OpenOcdProcess::~OpenOcdProcess() {
    Stop();
}

// ========================================================================
//  Start
// ========================================================================

Status OpenOcdProcess::Start(const TargetConfig& cfg) {
    // ---------- 前置校验 ----------
    if (cfg.executable.empty()) {
        return Status::Fail(kErrOpenocdStart,
                            "OpenOCD executable path is empty",
                            {{"config", "executable"}});
    }

    {
        std::lock_guard lock(mutex_);
        if (state_ != State::kStopped) {
            return Status::Fail(kErrOpenocdStart,
                                "OpenOcdProcess already started (state=" +
                                    std::string(ToString(state_)) + ")");
        }
        SetState(State::kStarting);
    }

    telnet_port_ = cfg.telnet_port;
    connect_timeout_ = cfg.connect_timeout;

    SIXER_LOGI("dal", "Starting OpenOCD: {} (port={}, timeout={}ms)",
               cfg.executable, telnet_port_, connect_timeout_.count());

    // ---------- 构建命令行 ----------
    std::string cmdLine = BuildCmdLine(cfg);

    // ---------- CreateProcess ----------
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    // lpCommandLine 需为可修改的字符串（CreateProcessA 可能修改）
    std::vector<char> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back('\0');

    BOOL ok = CreateProcessA(
        nullptr,                // lpApplicationName: 由命令行首段解析
        cmdBuf.data(),          // lpCommandLine
        nullptr, nullptr,       // 进程/线程安全属性（默认）
        FALSE,                  // 不继承句柄
        0,                      // 创建标志（默认）
        nullptr,                // 环境块（继承父进程）
        nullptr,                // 工作目录（继承父进程）
        &si, &pi);

    if (!ok) {
        DWORD err = GetLastError();
        SetState(State::kError);
        SIXER_LOGE("dal", "CreateProcess failed: {} (error={})", cfg.executable, err);
        return Status::Fail(kErrOpenocdStart,
                            "CreateProcess failed: " + cfg.executable,
                            {{"win32_error", err}});
    }

    CloseHandle(pi.hThread);          // 不需要线程句柄
    process_handle_ = pi.hProcess;

    SIXER_LOGI("dal", "OpenOCD started (pid={})",
               GetProcessId(pi.hProcess));

    // ---------- 拉起监控线程 ----------
    watchdog_stop_ = false;
    watchdog_ = std::thread(&OpenOcdProcess::WatchdogLoop, this);

    // ---------- 轮询端口就绪 ----------
    auto deadline = std::chrono::steady_clock::now() + connect_timeout_;
    bool portReady = false;

    while (std::chrono::steady_clock::now() < deadline) {
        if (!IsAlive()) {
            // 进程在端口就绪之前就退出了 → 启动失败
            SetState(State::kError);
            SIXER_LOGE("dal", "OpenOCD exited before port {} became ready", telnet_port_);
            // 等待监控线程结束（进程已死，WaitForSingleObject 立即返回）
            // 先标记 stop 防止 watchdog 触发回调
            watchdog_stop_ = true;
            if (watchdog_.joinable())
                watchdog_.join();
            return Status::Fail(kErrProcessCrash,
                                "OpenOCD exited before port became ready");
        }

        if (ProbePort(telnet_port_)) {
            portReady = true;
            break;
        }

        // ponytail: 100ms 轮询间隔；端口检测超时 200ms，
        // connect_timeout/100 次最大尝试 ≈ 300 次 / 30s 默认超时
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (!portReady) {
        SetState(State::kError);
        SIXER_LOGE("dal", "Port {} not ready after {}ms; killing OpenOCD",
                   telnet_port_, connect_timeout_.count());
        // 先标记停止意图，防止 watchdog 误判为崩溃
        watchdog_stop_ = true;
        // 强杀进程（TerminateProcess 会导致 watchdog 的 WaitForSingleObject 返回，
        // 但 watchdog 检查 watchdog_stop_ 后会静默退出）
        HANDLE h = static_cast<HANDLE>(process_handle_);
        TerminateProcess(h, 1);
        WaitForSingleObject(h, 5000);
        CloseHandle(h);
        process_handle_ = nullptr;
        if (watchdog_.joinable())
            watchdog_.join();
        return Status::Fail(kErrTimeout,
                            "OpenOCD port " + std::to_string(telnet_port_) +
                                " not ready within " +
                                std::to_string(connect_timeout_.count()) + "ms");
    }

    SetState(State::kReady);
    SIXER_LOGI("dal", "OpenOCD ready on port {}", telnet_port_);
    return Status::Ok();
}

// ========================================================================
//  Stop
// ========================================================================

void OpenOcdProcess::Stop() {
    // 提前取状态，避免长时间持锁
    State current;
    {
        std::lock_guard lock(mutex_);
        current = state_;
    }

    if (current == State::kStopped) {
        return; // 已经是停止状态，no-op
    }

    SIXER_LOGI("dal", "Stopping OpenOCD (state={})", ToString(current));

    // 清除回调（持锁，避免与 SetEventCallback data race），防止 Stop() 期间触发
    {
        std::lock_guard lock(mutex_);
        event_cb_ = {};
    }

    // 先标记停止意图，防止 watchdog 误判崩溃
    watchdog_stop_ = true;

    HANDLE h = static_cast<HANDLE>(process_handle_);
    if (h && h != INVALID_HANDLE_VALUE) {
        if (IsAlive()) {
            // 优雅等待：给进程 2 秒自行退出
            SIXER_LOGD("dal", "Waiting for OpenOCD to exit gracefully...");
            DWORD waitResult = WaitForSingleObject(h, 2000);

            if (waitResult == WAIT_TIMEOUT) {
                SIXER_LOGW("dal", "OpenOCD did not exit gracefully; force-killing");
                TerminateProcess(h, 1);
                // 等待强杀生效
                WaitForSingleObject(h, 5000);
            } else {
                SIXER_LOGI("dal", "OpenOCD exited gracefully");
            }
        }
        CloseHandle(h);
        process_handle_ = nullptr;
    }

    // 监控线程此时必已或即将退出（进程句柄已触发），join 等待
    if (watchdog_.joinable()) {
        watchdog_.join();
    }

    SetState(State::kStopped);
    SIXER_LOGI("dal", "OpenOCD stopped");
}

// ========================================================================
//  IsAlive
// ========================================================================

bool OpenOcdProcess::IsAlive() const {
    HANDLE h = static_cast<HANDLE>(process_handle_);
    if (!h || h == INVALID_HANDLE_VALUE)
        return false;
    DWORD result = WaitForSingleObject(h, 0);
    return result == WAIT_TIMEOUT; // 句柄活跃即"进程还在跑"
}

// ========================================================================
//  GetState / SetState
// ========================================================================

OpenOcdProcess::State OpenOcdProcess::GetState() const {
    std::lock_guard lock(mutex_);
    return state_;
}

void OpenOcdProcess::SetState(State s) {
    state_ = s;
}

// ========================================================================
//  SetEventCallback
// ========================================================================

void OpenOcdProcess::SetEventCallback(std::function<void(const TargetEvent&)> cb) {
    std::lock_guard lock(mutex_);
    event_cb_ = std::move(cb);
}

// ========================================================================
//  WatchdogLoop
// ========================================================================

void OpenOcdProcess::WatchdogLoop() {
    HANDLE h = static_cast<HANDLE>(process_handle_);
    if (!h) return;

    // 阻塞等待进程退出（进程句柄被触发）
    WaitForSingleObject(h, INFINITE);

    if (watchdog_stop_.load())
        return; // 正常的 Stop() 流程，不触发回调

    DWORD exitCode = 0;
    GetExitCodeProcess(h, &exitCode);

    // 仅在 kReady 状态崩溃时触发 ProbeLost —— kStarting 时崩溃由 Start()
    // 通过返回值直接报告，避免消费者收到双重通知（返回值 + 事件）。
    {
        std::lock_guard lock(mutex_);
        if (state_ != State::kReady) {
            SIXER_LOGW("dal",
                       "OpenOCD exited during startup (exit code={}), "
                       "skipping ProbeLost (Start() will report)",
                       exitCode);
            state_ = State::kError;
            return;
        }
        state_ = State::kError;
    }

    SIXER_LOGW("dal", "OpenOCD crashed unexpectedly (exit code={})", exitCode);

    // 触发 ProbeLost 回调
    std::function<void(const TargetEvent&)> cb;
    {
        std::lock_guard lock(mutex_);
        cb = event_cb_;
    }
    if (cb) {
        TargetEvent evt;
        evt.type = TargetEvent::Type::kProbeLost;
        evt.detail =
            "OpenOCD process exited unexpectedly (exit code: " +
            std::to_string(exitCode) + ")";
        cb(evt);
    }
}

// ========================================================================
//  ProbePort — TCP connect 试探
// ========================================================================

bool OpenOcdProcess::ProbePort(uint16_t port) {
    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET)
        return false;

    SocketCloser closer{sock};

    // 设为非阻塞，connect + select 控制超时
    u_long mode = 1;
    ioctlsocket(sock, FIONBIO, &mode);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // 127.0.0.1

    int rc = connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    if (rc == 0)
        return true; // 立即连上（罕见，但合法）

    if (WSAGetLastError() != WSAEWOULDBLOCK)
        return false; // 硬错误（端口未监听等）

    // select 等待可写即连接成功
    fd_set writeSet;
    FD_ZERO(&writeSet);
    FD_SET(sock, &writeSet);
    timeval tv{0, 200000}; // 200ms 单次探测超时

    rc = select(0, nullptr, &writeSet, nullptr, &tv);
    if (rc <= 0)
        return false;

    // select 返回 writable ≠ 连接真正成功（防火墙 drop 等场景）。
    // 用 SO_ERROR 确认 socket 无待处理错误。
    int soErr = 0;
    int soLen = sizeof(soErr);
    getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &soLen);
    return soErr == 0;
}

// ========================================================================
//  BuildCmdLine
// ========================================================================

std::string OpenOcdProcess::BuildCmdLine(const TargetConfig& cfg) {
    // 规则：可执行文件路径用双引号包裹，各参数以空格拼接
    std::ostringstream oss;
    oss << "\"" << cfg.executable << "\"";
    for (const auto& arg : cfg.openocd_args)
        oss << " " << arg;
    return oss.str();
}

} // namespace sixer::dal

#else  // !_WIN32 — 暂不支持其他平台
#error "OpenOcdProcess: only Windows (Win32) is currently supported. Unix implementation TBD."
#endif
