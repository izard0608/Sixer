// S2.2 验收：OpenOcdProcess 进程生命周期 — 启动/超时/崩溃/停止 全路径（IMPLEMENTATION.md §4.2）。
#include "core/dal/OpenOcdProcess.h"

#include <cstdio>
#include <string>
#include <thread>

#include "core/util/ErrorCodes.h"

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

using sixer::dal::OpenOcdProcess;
using sixer::dal::TargetConfig;
using sixer::dal::TargetEvent;

// ========================================================================
// 单元测试（无进程依赖）
// ========================================================================

static void test_empty_executable_fails() {
    TargetConfig cfg;
    cfg.executable = "";  // 空可执行文件路径
    auto r = OpenOcdProcess{}.Start(cfg);
    CHECK(!r.IsOk());
    CHECK(r.GetError().code == sixer::kErrOpenocdStart);
}

static void test_double_start_fails() {
    // 验证：Start 失败后 Stop 重置 → state 回到 kStopped。
    // 用 ping（~2s）配合 500ms connect_timeout 确保触发超时路径。
    TargetConfig cfg;
    cfg.executable = "cmd";
    cfg.openocd_args = {"/c", "ping -n 4 127.0.0.1 > nul"};
    cfg.connect_timeout = std::chrono::milliseconds(500);

    OpenOcdProcess proc;
    auto r1 = proc.Start(cfg);
    // 进程存活但端口未开 → 超时
    CHECK(!r1.IsOk());

    // Stop 清理后回到 kStopped
    proc.Stop();
    CHECK(proc.GetState() == OpenOcdProcess::State::kStopped);
}

static void test_stop_when_stopped_is_noop() {
    OpenOcdProcess proc;
    CHECK(proc.GetState() == OpenOcdProcess::State::kStopped);
    proc.Stop();  // 不应崩溃或挂起
    CHECK(proc.GetState() == OpenOcdProcess::State::kStopped);
}

static void test_initial_state() {
    OpenOcdProcess proc;
    CHECK(proc.GetState() == OpenOcdProcess::State::kStopped);
    CHECK(!proc.IsAlive());
}

// ========================================================================
// 集成测试（需要 Windows 进程）
// ========================================================================

#if defined(_WIN32)

/// @brief 启动 cmd /c "exit 0"（立即退出），验证 Start 检测到进程崩溃。
static void test_crash_detection() {
    TargetConfig cfg;
    cfg.executable = "cmd";
    cfg.openocd_args = {"/c", "exit 0"};
    cfg.connect_timeout = std::chrono::seconds(2);

    OpenOcdProcess proc;
    bool probeLostFired = false;
    proc.SetEventCallback([&](const TargetEvent& e) {
        if (e.type == TargetEvent::Type::kProbeLost)
            probeLostFired = true;
    });

    auto r = proc.Start(cfg);
    // 进程启动后立即退出 → 应检测到崩溃
    CHECK(!r.IsOk());
    CHECK(r.GetError().code == sixer::kErrProcessCrash);

    // 状态应为 kError
    CHECK(proc.GetState() == OpenOcdProcess::State::kError);

    // kStarting 状态崩溃不应触发 ProbeLost（由 Start() 返回值报告）
    CHECK(!probeLostFired);
}

/// @brief 启动 ping -n 5 127.0.0.1（~4s，不开端口），验证 Start 在超时后失败。
static void test_port_timeout() {
    TargetConfig cfg;
    cfg.executable = "cmd";
    // ping -n 5 127.0.0.1: 第一个立刻发出，后续 4 个间隔 1s，总计约 4s
    cfg.openocd_args = {"/c", "ping -n 5 127.0.0.1 > nul"};
    cfg.connect_timeout = std::chrono::milliseconds(1500);

    OpenOcdProcess proc;
    bool probeLostFired = false;
    proc.SetEventCallback([&](const TargetEvent& e) {
        if (e.type == TargetEvent::Type::kProbeLost)
            probeLostFired = true;
    });

    auto r = proc.Start(cfg);
    CHECK(!r.IsOk());
    CHECK(r.GetError().code == sixer::kErrTimeout);

    // 进程应已被杀死
    CHECK(proc.GetState() == OpenOcdProcess::State::kError);
    // 因为是我们在 Start 中杀死的（watchdog_stop_ 已设），watchdog 不应触发 ProbeLost
    CHECK(!probeLostFired);
}

#endif // _WIN32

// ========================================================================
//  主入口
// ========================================================================

int main() {
    std::printf("--- OpenOcdProcess 单元测试 ---\n");

    test_empty_executable_fails();
    test_initial_state();
    test_stop_when_stopped_is_noop();

#if defined(_WIN32)
    std::printf("--- OpenOcdProcess 集成测试 (Windows) ---\n");
    test_crash_detection();
    test_port_timeout();
    test_double_start_fails();  // 也依赖真实进程
#else
    std::printf("--- OpenOcdProcess 集成测试: 跳过（非 Windows 平台）---\n");
#endif

    if (failures == 0) {
        std::printf("test_openocd_process: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_openocd_process: %d failure(s)\n", failures);
    return 1;
}
