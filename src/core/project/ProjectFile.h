#pragma once
/// @file ProjectFile.h
/// @brief 工程文件数据类型 — 与 .sixer.json JSON schema (§6.7) 1:1 映射。
///
/// S2.4 仅定义数据类型 + ToTargetConfig 映射；Load/Save/Validate 推迟到 S8。

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace sixer::project {

/// @brief 目标芯片描述。
struct TargetDescriptor {
    /// @brief MCU 型号标识（如 "STM32F407VG"）。
    std::string mcu;

    /// @brief Flash 基址与大小描述（如 "0x08000000, 0x100000"）。
    std::string flash_bank;
};

/// @brief 工具链描述（当前仅记录路径，探测推迟到 S8）。
struct ToolchainDescriptor {
    /// @brief 编译器可执行文件名或路径（如 "arm-none-eabi-gcc"）。
    std::string compiler;

    /// @brief objcopy 可执行文件名或路径（如 "arm-none-eabi-objcopy"）。
    std::string objcopy;
};

/// @brief 固件镜像路径。
struct ImageDescriptor {
    /// @brief ELF 文件路径（含调试符号）。
    std::string elf;

    /// @brief Intel HEX 文件路径。
    std::string hex;

    /// @brief 裸二进制文件路径。
    std::string bin;
};

/// @brief OpenOCD 后端配置。
struct OpenOcdDescriptor {
    /// @brief OpenOCD 配置文件列表（如 {"target/stm32f4x.cfg", "interface/stlink.cfg"}）。
    std::vector<std::string> config;

    /// @brief 适配器时钟频率（Hz），默认 2 MHz。
    uint32_t adapter_speed_hz = 2000000;
};

/// @brief SWO/ITM Trace 配置。
struct TraceDescriptor {
    /// @brief SWO 输出频率（Hz）。
    uint32_t swo_freq = 2000000;

    /// @brief 使能的 ITM 激励端口列表（0–31）。
    std::vector<int> ports;
};

/// @brief 工程文件顶层结构，与 .sixer.json schema 1:1 对应。
///
/// @note 未知 JSON 字段保留在 extra 中，向前兼容。
struct ProjectFile {
    /// @brief Schema 版本号，当前为 1。
    int schema_version = 1;

    /// @brief 工程名称。
    std::string name;

    /// @brief 目标芯片描述。
    TargetDescriptor target;

    /// @brief 工具链描述（S8 前仅作记录）。
    ToolchainDescriptor toolchain;

    /// @brief 固件镜像路径。
    ImageDescriptor image;

    /// @brief OpenOCD 后端配置。
    OpenOcdDescriptor openocd;

    /// @brief SWO/ITM Trace 配置。
    TraceDescriptor trace;

    /// @brief 未识别字段保留区，向前兼容。
    nlohmann::json extra;
};

} // namespace sixer::project
