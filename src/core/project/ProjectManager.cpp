/// @file ProjectManager.cpp
/// @brief ProjectManager 实现 — S2.4 最小版：ToTargetConfig 映射。

#include "ProjectManager.h"

#include <chrono>

using namespace std::chrono_literals;

namespace sixer::project {

dal::TargetConfig ProjectManager::ToTargetConfig(const ProjectFile& pf) {
    dal::TargetConfig cfg;

    // ponytail: OpenOCD 可执行文件硬编码为 "openocd"（PATH 中查找）。
    // S8 toolchain 探测后改为 ToolchainDetector 返回的路径。
    cfg.backend = "openocd";
    cfg.executable = "openocd";

    // 展开 config 列表为 openocd 命令行参数：每条前加 "-f"
    cfg.openocd_args.reserve(pf.openocd.config.size() * 2);
    for (const auto& c : pf.openocd.config) {
        cfg.openocd_args.push_back("-f");
        cfg.openocd_args.push_back(c);
    }

    cfg.telnet_port = 4444;
    cfg.gdb_port = 3333;
    cfg.adapter_speed_hz = pf.openocd.adapter_speed_hz;
    cfg.connect_timeout = 30s;
    cfg.cmd_timeout = 30s;

    return cfg;
}

} // namespace sixer::project
