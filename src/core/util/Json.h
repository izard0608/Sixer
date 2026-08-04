#pragma once
/// @file Json.h
/// @brief 项目级 JSON 类型别名，引入第三方 nlohmann::json 作为唯一结构化数据载体。
///
/// 全项目统一使用 sixer::Json 替代裸 nlohmann::json，便于将来替换 JSON 后端时
/// 只改一处。JSON 序列化只在 RPC 与日志边界发生，热路径禁止调用。

#include <nlohmann/json.hpp>

namespace sixer {

    /// @brief 项目级 JSON 类型别名。
    using Json = nlohmann::json;

} // namespace sixer
