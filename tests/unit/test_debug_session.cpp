#include "core/debug/DebugSession.h"

#include <cstdio>

#include "core/util/ErrorCodes.h"

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

using sixer::debug::DebugSession;
using sixer::debug::SessionState;
using sixer::debug::StepMode;

static void test_initial_state_and_breakpoints() {
    DebugSession session;
    CHECK(session.state() == SessionState::Detached);
    auto breakpoints = session.listBreakpoints();
    CHECK(breakpoints.IsOk());
    CHECK(breakpoints.Value().empty());
}

static void test_operations_require_connection() {
    DebugSession session;
    CHECK(session.run().GetError().code == sixer::kErrTargetNotConnected);
    CHECK(session.halt().GetError().code == sixer::kErrTargetNotConnected);
    CHECK(session.step(StepMode::Into).GetError().code == sixer::kErrTargetNotConnected);
    CHECK(session.readRegisters().GetError().code == sixer::kErrTargetNotConnected);
    CHECK(session.writeRegister("r0", 1).GetError().code == sixer::kErrTargetNotConnected);
    CHECK(session.readMemory(0, 1).GetError().code == sixer::kErrTargetNotConnected);
    CHECK(session.writeMemory(0, {0}).GetError().code == sixer::kErrTargetNotConnected);
}

static void test_unsupported_step_modes() {
    DebugSession session;
    CHECK(session.step(StepMode::Over).GetError().code == sixer::kErrNotImplemented);
    CHECK(session.step(StepMode::OutOf).GetError().code == sixer::kErrNotImplemented);
}

int main() {
    test_initial_state_and_breakpoints();
    test_operations_require_connection();
    test_unsupported_step_modes();
    if (failures == 0) {
        std::printf("test_debug_session: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_debug_session: %d failure(s)\n", failures);
    return 1;
}
