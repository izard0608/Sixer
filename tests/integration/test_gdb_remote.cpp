#include "core/dal/GdbRemoteClient.h"
#include "core/dal/TargetConfig.h"
#include "core/dal/Breakpoint.h"
#include "tests/mocks/gdb/MockGdbServer.h"

#include <cstdio>
#include <vector>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

int main() {
    sixer::testing::MockGdbServer mock;
    CHECK(mock.Start(14610));
    sixer::dal::TargetConfig cfg;
    cfg.gdb_port = 14610;
    cfg.cmd_timeout = std::chrono::seconds(2);
    sixer::dal::GdbRemoteClient client(cfg);

    CHECK(client.Connect().IsOk());
    auto memory = client.ReadMemory(0x10, 4);
    CHECK(memory.IsOk() && memory.Value() == std::vector<uint8_t>({0x10, 0x11, 0x12, 0x13}));
    const uint8_t bytes[] = {0xaa, 0xbb};
    CHECK(client.WriteMemory(0x10, bytes, 2).IsOk());
    memory = client.ReadMemory(0x10, 4);
    CHECK(memory.IsOk() && memory.Value() == std::vector<uint8_t>({0xaa, 0xbb, 0x12, 0x13}));
    auto regs = client.ReadRegisters();
    CHECK(regs.IsOk() && regs.Value().regs.size() == 17 && regs.Value().regs[15].value == 0x100f);
    CHECK(client.WriteRegister("pc", 0x08000101).IsOk());
    CHECK(client.SetBreakpoint({0x08000000, 2, sixer::dal::Breakpoint::Kind::kSoftware}).IsOk());
    CHECK(client.SetBreakpoint({0x20000000, 4, sixer::dal::Breakpoint::Kind::kReadWatch}).IsOk());
    CHECK(client.ClearBreakpoint({0x08000000, 2, sixer::dal::Breakpoint::Kind::kSoftware}).IsOk());
    client.Disconnect();
    mock.Stop();
    return failures == 0 ? 0 : 1;
}
