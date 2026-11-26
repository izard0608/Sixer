// S2.4 验收：ProjectFile 数据类型 + ToTargetConfig 映射（IMPLEMENTATION.md §4.2）。

#include "core/project/ProjectManager.h"

#include <cstdio>

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

using sixer::project::ProjectFile;
using sixer::project::ProjectManager;
using sixer::project::OpenOcdDescriptor;
using sixer::project::TraceDescriptor;

// ========================================================================
//  ProjectFile 数据类型测试
// ========================================================================

static void test_project_file_defaults() {
    ProjectFile pf;
    CHECK(pf.schema_version == 1);
    CHECK(pf.name.empty());
    CHECK(pf.target.mcu.empty());
    CHECK(pf.target.flash_bank.empty());
    CHECK(pf.openocd.adapter_speed_hz == 2000000);
    CHECK(pf.trace.swo_freq == 2000000);
    CHECK(pf.trace.ports.empty());
}

static void test_project_file_populated() {
    ProjectFile pf;
    pf.schema_version = 1;
    pf.name = "demo";
    pf.target.mcu = "STM32F407VG";
    pf.target.flash_bank = "0x08000000, 0x100000";
    pf.toolchain.compiler = "arm-none-eabi-gcc";
    pf.toolchain.objcopy = "arm-none-eabi-objcopy";
    pf.image.elf = "build/demo.elf";
    pf.image.hex = "build/demo.hex";
    pf.image.bin = "build/demo.bin";
    pf.openocd.config = {"target/stm32f4x.cfg", "interface/stlink.cfg"};
    pf.openocd.adapter_speed_hz = 4000000;
    pf.trace.swo_freq = 1000000;
    pf.trace.ports = {0, 1, 2};

    CHECK(pf.name == "demo");
    CHECK(pf.target.mcu == "STM32F407VG");
    CHECK(pf.openocd.config.size() == 2);
    CHECK(pf.openocd.config[0] == "target/stm32f4x.cfg");
    CHECK(pf.openocd.config[1] == "interface/stlink.cfg");
    CHECK(pf.openocd.adapter_speed_hz == 4000000);
    CHECK(pf.trace.swo_freq == 1000000);
    CHECK(pf.trace.ports.size() == 3);
    CHECK(pf.trace.ports[2] == 2);
}

// ========================================================================
//  ToTargetConfig 映射测试
// ========================================================================

static void test_to_target_config_basic() {
    ProjectFile pf;
    pf.openocd.config = {"target/stm32f4x.cfg", "interface/stlink.cfg"};
    pf.openocd.adapter_speed_hz = 2000000;

    ProjectManager mgr;
    auto cfg = mgr.ToTargetConfig(pf);

    CHECK(cfg.backend == "openocd");
    CHECK(cfg.executable == "openocd");
    CHECK(cfg.telnet_port == 4444);
    CHECK(cfg.gdb_port == 3333);
    CHECK(cfg.adapter_speed_hz == 2000000);

    // config 展开为 -f <file> 对
    CHECK(cfg.openocd_args.size() == 4);
    CHECK(cfg.openocd_args[0] == "-f");
    CHECK(cfg.openocd_args[1] == "target/stm32f4x.cfg");
    CHECK(cfg.openocd_args[2] == "-f");
    CHECK(cfg.openocd_args[3] == "interface/stlink.cfg");

    // 默认超时
    using namespace std::chrono_literals;
    CHECK(cfg.connect_timeout == 30s);
    CHECK(cfg.cmd_timeout == 30s);
}

static void test_to_target_config_empty_config() {
    ProjectFile pf;
    // 无 openocd config 条目

    ProjectManager mgr;
    auto cfg = mgr.ToTargetConfig(pf);

    CHECK(cfg.openocd_args.empty());
    CHECK(cfg.executable == "openocd");
}

static void test_to_target_config_single_config() {
    ProjectFile pf;
    pf.openocd.config = {"board/custom.cfg"};

    ProjectManager mgr;
    auto cfg = mgr.ToTargetConfig(pf);

    CHECK(cfg.openocd_args.size() == 2);
    CHECK(cfg.openocd_args[0] == "-f");
    CHECK(cfg.openocd_args[1] == "board/custom.cfg");
}

static void test_to_target_config_adapter_speed_passthrough() {
    ProjectFile pf;
    pf.openocd.adapter_speed_hz = 18000000; // 18 MHz

    ProjectManager mgr;
    auto cfg = mgr.ToTargetConfig(pf);

    CHECK(cfg.adapter_speed_hz == 18000000);
}

// ========================================================================
//  主入口
// ========================================================================

int main() {
    std::printf("--- ProjectFile + ToTargetConfig 单元测试 (S2.4) ---\n");

    test_project_file_defaults();
    test_project_file_populated();
    test_to_target_config_basic();
    test_to_target_config_empty_config();
    test_to_target_config_single_config();
    test_to_target_config_adapter_speed_passthrough();

    if (failures == 0) {
        std::printf("test_project_manager: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_project_manager: %d failure(s)\n", failures);
    return 1;
}
