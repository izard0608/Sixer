#pragma once
/// @file TargetConfig.h
/// @brief 目标连接配置 — 描述如何连接一个调试目标。
///
/// 所有字段均有默认值，最小使用场景只需设置 executable 与 openocd_args 即可传给 DAL。

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace sixer::dal {

    /// @brief 目标连接配置，封装调试器后端、OpenOCD 参数、端口与超时。
    ///
    /// 所有字段均有默认值，最小使用场景只需设置 executable 与 openocd_args。
    struct TargetConfig {
        /// @brief 后端标识："openocd"（默认）| 未来 "jlink"。
        std::string backend = "openocd";

        /// @brief OpenOCD 可执行文件路径（必填）。
        std::string executable;

        /// @brief 传给 OpenOCD 的额外参数，如 {"-f","interface/stlink.cfg","-f","target/stm32f4x.cfg"}。
        std::vector<std::string> openocd_args;

        /// @brief telnet 命令通道端口。
        uint16_t telnet_port = 4444;

        /// @brief OpenOCD GDB server（GDB-RSP）端口；首次数据操作时惰性连接。
        uint16_t gdb_port = 3333;

        /// @brief 适配器时钟频率（Hz）。
        uint32_t adapter_speed_hz = 2000000;

        /// @brief 等待 OpenOCD 进程启动 + 端口就绪的最大时间。
        std::chrono::milliseconds connect_timeout{30000};

        /// @brief 单条 telnet 命令的最大等待时间。
        std::chrono::milliseconds cmd_timeout{30000};
    };

} // namespace sixer::dal
