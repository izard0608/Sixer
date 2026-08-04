#pragma once
/// @file RegisterBank.h
/// @brief 架构无关的寄存器模型 — 按名称访问寄存器，索引仅作内部表示。
///
/// RegisterBank 提供按名称（如 "pc", "r0"）读写寄存器的能力，新增架构只需
/// 修改 ArchInfo 与后端，上层代码不动。

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sixer::dal {

    /// @brief 单个寄存器的名称、位宽与当前值。
    struct Register {
        /// @brief 架构无关的寄存器名（如 "r0", "pc", "xpsr"）。
        std::string name;

        /// @brief 寄存器位宽：32 或 64。
        uint8_t width = 32;

        /// @brief 当前寄存器值。
        uint64_t value = 0;
    };

    /// @brief ISA 元信息：指令集、指针宽度、核心寄存器名序。
    ///
    /// 寄存器名序（core_regs）定义了 RegisterBank::regs 的解释方式：
    /// core_regs[i] 对应 regs[i]，上层按名称而非索引访问。
    struct ArchInfo {
        /// @brief ISA 标识："cortex-m" | "riscv32" | ...（后端上报或静态表填入）。
        std::string isa;

        /// @brief 指针宽度（字节）：4（32-bit）或 8（64-bit）。
        uint8_t ptr_size = 4;

        /// @brief 核心寄存器名序，含 pc/sp/xpsr 等。
        std::vector<std::string> core_regs;
    };

    /// @brief 寄存器组：架构元信息 + 按 core_regs 顺序排列的寄存器值列表。
    ///
    /// 使用示例：
    /// @code
    ///   RegisterBank rb;
    ///   rb.arch = ArchInfo{.isa = "cortex-m", .ptr_size = 4,
    ///                      .core_regs = {"r0",...,"pc","xpsr"}};
    ///   rb.regs = {Register{"r0", 32, 0}, ..., Register{"pc", 32, 0x08000000}};
    ///   auto pc = rb.Get("pc");          // -> optional<uint64_t>(0x08000000)
    ///   rb.Set("r0", 42);                 // -> true
    /// @endcode
    struct RegisterBank {
        /// @brief 架构元信息（ISA、指针宽度、寄存器名序）。
        ArchInfo arch;

        /// @brief 寄存器值列表，按 arch.core_regs 顺序排列。
        std::vector<Register> regs;

        /// @brief 按名称查找寄存器值。
        /// @param name 寄存器名（如 "pc", "r0", "xpsr"）。
        /// @return 找到则返回寄存器值；未知名返回 std::nullopt。
        [[nodiscard]] std::optional<uint64_t> Get(const std::string_view name) const {
            // ponytail: O(n) 线性搜索。寄存器数 > 200 时换 unordered_map。
            for (const auto& r : regs)
                if (r.name == name)
                    return r.value;
            return std::nullopt;
        }

        /// @brief 按索引读取寄存器值（GDB-RDP 协议内部使用，不出 DAL）。
        /// @param idx 0-based 索引，须 < regs.size()。
        /// @return 找到返回寄存器值；越界返回 std::nullopt。
        [[nodiscard]] std::optional<uint64_t> Get(const size_t idx) const {
            if (idx >= regs.size())
                return std::nullopt;
            return regs[idx].value;
        }

        /// @brief 按名称设置寄存器值。
        /// @param name 寄存器名。
        /// @param v 新值。
        /// @return true 表示找到并已更新；false 表示未知名，值未修改。
        bool Set(const std::string_view name, const uint64_t v) {
            // ponytail: O(n) 线性搜索。
            for (auto& r : regs)
                if (r.name == name) {
                    r.value = v;
                    return true;
                }
            return false;
        }
    };

} // namespace sixer::dal
