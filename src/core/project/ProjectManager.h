#pragma once
/// @file ProjectManager.h
/// @brief 工程管理器 — S2.4 最小版：仅 ToTargetConfig 映射。
///
/// Load/Save/Validate 推迟到 S8；ToolchainDetector 也推迟到 S8。

#include "ProjectFile.h"
#include "core/dal/TargetConfig.h"
// ponytail: Error.h 暂未使用（ToTargetConfig 返回值）；S8 加 Load/Save/Validate 时恢复。

namespace sixer::project {

/// @brief 工程管理器：工程配置 ↔ DAL 配置的桥接。
///
/// S2.4 最小职责：将 ProjectFile 映射为 dal::TargetConfig，
/// 使上层无需理解工程文件细节即可构建 DAL 连接参数。
class ProjectManager {
public:
    ProjectManager() = default;

    /// @brief 将工程文件映射为 DAL 目标配置。
    ///
    /// 映射规则：
    /// - executable → "openocd"（硬编码，S8 支持 toolchain 探测后更换）。
    /// - openocd_args → 每个 config 条目前加 "-f"。
    /// - telnet_port / gdb_port → 使用默认值（4444 / 3333）。
    /// - adapter_speed_hz → 直接映射。
    /// - connect_timeout / cmd_timeout → 默认 30 秒。
    ///
    /// @param pf 已填充的工程文件（S8 前由调用方手动构造或从 JSON 解析）。
    /// @return 可用于 DeviceController::Connect 的 TargetConfig。
    dal::TargetConfig ToTargetConfig(const ProjectFile& pf);
};

} // namespace sixer::project
