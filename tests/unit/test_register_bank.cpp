// S2.1 验收：RegisterBank 按名称/索引读写、未知名处理（IMPLEMENTATION.md §4.2）。
#include "core/dal/RegisterBank.h"

#include <cstdio>
#include <string>

using sixer::dal::ArchInfo;
using sixer::dal::Register;
using sixer::dal::RegisterBank;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

/// @brief 构造一个 Cortex-M 典型寄存器组用于测试。
static RegisterBank MakeCortexM() {
    RegisterBank rb;
    rb.arch.isa = "cortex-m";
    rb.arch.ptr_size = 4;
    rb.arch.core_regs = {"r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7",
                        "r8", "r9", "r10", "r11", "r12", "sp", "lr", "pc", "xpsr"};
    for (size_t i = 0; i < rb.arch.core_regs.size(); ++i) {
        rb.regs.push_back(Register{rb.arch.core_regs[i], 32, 0});
    }
    // 设置一些已知值
    rb.Set("pc", 0x08001234);
    rb.Set("sp", 0x20010000);
    rb.Set("r0", 42);
    return rb;
}

int main() {
    // 1) 按名称读取成功
    {
        auto rb = MakeCortexM();
        CHECK(rb.Get("pc").value() == 0x08001234);
        CHECK(rb.Get("sp").value() == 0x20010000);
        CHECK(rb.Get("r0").value() == 42);
    }

    // 2) 按名称读取 — 未知名返回 nullopt
    {
        auto rb = MakeCortexM();
        CHECK(!rb.Get("nonexistent").has_value());
        CHECK(!rb.Get("").has_value());      // 空名称
    }

    // 3) 按索引读取
    {
        auto rb = MakeCortexM();
        // pc 是 core_regs[15]，即 regs[15]
        CHECK(rb.Get(15).value() == 0x08001234);
        // r0 是 core_regs[0]
        CHECK(rb.Get(0).value() == 42);
    }

    // 4) 按索引读取 — 越界返回 nullopt
    {
        auto rb = MakeCortexM();
        CHECK(!rb.Get(rb.regs.size()).has_value());
        CHECK(!rb.Get(9999).has_value());
    }

    // 5) 按名称设置成功
    {
        auto rb = MakeCortexM();
        CHECK(rb.Set("r0", 99));
        CHECK(rb.Get("r0").value() == 99);
    }

    // 6) 按名称设置 — 未知名返回 false
    {
        auto rb = MakeCortexM();
        CHECK(!rb.Set("badreg", 1));
    }

    // 7) ArchInfo 默认值
    {
        RegisterBank rb;
        CHECK(rb.arch.ptr_size == 4);
        CHECK(rb.arch.isa.empty());
        CHECK(rb.arch.core_regs.empty());
        CHECK(rb.regs.empty());
    }

    // 8) Register 默认值
    {
        Register r;
        CHECK(r.name.empty());
        CHECK(r.width == 32);
        CHECK(r.value == 0);
    }

    // 9) 空 RegisterBank 读写安全
    {
        RegisterBank rb;
        CHECK(!rb.Get("pc").has_value());
        CHECK(!rb.Get(0).has_value());
        CHECK(!rb.Set("pc", 0));
    }

    // 10) RV32 架构（验证架构无关设计）
    {
        RegisterBank rb;
        rb.arch.isa = "riscv32";
        rb.arch.ptr_size = 4;
        rb.arch.core_regs = {"zero", "ra", "sp", "gp", "tp", "t0", "t1", "t2",
                            "s0", "s1", "a0", "a1", "a2", "a3", "a4", "a5",
                            "pc"};
        for (size_t i = 0; i < rb.arch.core_regs.size(); ++i)
            rb.regs.push_back(Register{rb.arch.core_regs[i], 32, 0});
        rb.Set("pc", 0x20000000);
        rb.Set("sp", 0x80004000);
        CHECK(rb.Get("pc").value() == 0x20000000);
        CHECK(rb.Get("sp").value() == 0x80004000);
        CHECK(rb.Get("zero").value() == 0);
    }

    if (failures == 0) {
        std::printf("test_register_bank: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_register_bank: %d failure(s)\n", failures);
    return 1;
}
