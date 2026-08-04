#pragma once
/// @file TelnetParser.h
/// @brief OpenOCD telnet 输出结构化解析器 — 将 OpenOCD 原始文本转为 TelnetResponse。
///
/// 所有 executeCommand 结果经本解析器结构化，绝不把原始文本直出 DAL。

#include <string>

#include "core/util/Error.h"

namespace sixer::dal {

    /// @brief 结构化 telnet 命令响应。
    ///
    /// ok==true 表示命令执行成功，output 含正常输出；
    /// ok==false 表示命令执行失败，error_text 含错误信息，code 为错误码。
    struct TelnetResponse {
        /// @brief 命令是否成功执行。
        bool ok = false;

        /// @brief 标准输出内容（命令的正常输出）。
        std::string output;

        /// @brief 标准错误内容（Error: 行及异常消息）。
        std::string error_text;

        /// @brief 错误码，成功时为 0，失败时对应 ErrorCodes.h 中的常量。
        int code = 0;
    };

    /// @brief OpenOCD telnet 输出解析器。
    ///
    /// 纯静态方法，无状态。输入 raw（OpenOCD telnet 一次命令的完整原始输出），
    /// 输出结构化 TelnetResponse。解析按行进行：
    /// - "Error:" 前缀 → error_text，标记 ok=false。
    /// - "Timed out" / "invalid command" → error_text，标记 ok=false。
    /// - 其余行 → output。
    ///
    /// 使用示例：
    /// @code
    ///   auto r = TelnetOutputParser::Parse(raw_output);
    ///   if (!r) return r;                  // 解析本身失败（空的输入等）
    ///   if (!r->Value().ok) {              // 命令执行失败
    ///       log(r->Value().error_text);
    ///       return Error{r->Value().code, r->Value().error_text};
    ///   }
    /// @endcode
    class TelnetOutputParser {
    public:
        TelnetOutputParser() = delete;

        /// @brief 解析 OpenOCD telnet 原始输出为结构化响应。
        /// @param raw OpenOCD telnet 一次命令的完整原始输出文本。
        /// @return 成功返回 TelnetResponse（ok 字段指示命令是否成功）；
        ///         输入为空时返回 fail（kErrTimeout/-1002）。
        static Result<TelnetResponse> Parse(std::string_view raw);
    };

} // namespace sixer::dal
