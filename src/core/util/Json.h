#pragma once
/// @file Json.h
/// @brief 项目级 JSON 类型别名，全项目统一使用 sixer::Json 替代裸 nlohmann::json。

#include <nlohmann/json.hpp>

namespace sixer {

    /// @brief 项目级 JSON 类型别名。
    // 统一别名便于替换 JSON 后端。JSON 序列化只在 RPC 与日志边界发生，热路径禁用。
    using Json = nlohmann::json;

} // namespace sixer
