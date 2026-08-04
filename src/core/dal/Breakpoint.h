#pragma once
/// @file Breakpoint.h
/// @brief 断点描述（DAL 与 Debug 模块共用）与复位类型枚举。

#include <cstdint>

namespace sixer::dal {

    /// @brief 断点描述，DAL 与 Debug 模块共用。
    ///
    /// 映射关系（GDB-RDP）：
    /// | Kind            | RDP packet | 说明                         |
    /// |-----------------|------------|------------------------------|
    /// | kSoftware       | Z0         | BKPT 指令注入，数量不限       |
    /// | kHardware       | Z1         | FPB 比较器，数量有限（~6）    |
    /// | kReadWatch      | Z2/Z3      | DWT 比较器，读监视            |
    /// | kWriteWatch     | Z2/Z4      | DWT 比较器，写监视            |
    struct Breakpoint {
        /// @brief 断点类型。
        enum class Kind {
            kSoftware,   ///< BKPT 指令注入（Z0）。
            kHardware,   ///< FPB 硬件比较器（Z1）。
            kReadWatch,  ///< DWT 读监视点（Z2/Z3）。
            kWriteWatch, ///< DWT 写监视点（Z2/Z4）。
        };

        /// @brief 断点地址。
        uint64_t addr = 0;

        /// @brief 断点长度（字节），软件断点默认 2（Thumb BKPT 为 16-bit）。
        uint32_t length = 2;

        /// @brief 断点类型，默认软件断点。
        Kind kind = Kind::kSoftware;
    };

    /// @brief 目标复位类型。
    enum class ResetKind {
        kSoft, ///< 软件复位：仅复位内核（NVIC AIRCR SYSRESETREQ），外设保持。
        kHard, ///< 硬件复位：拉低 nRST 引脚，全芯片复位。
    };

} // namespace sixer::dal
