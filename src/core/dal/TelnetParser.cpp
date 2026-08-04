/// @file TelnetParser.cpp
/// @brief TelnetOutputParser 实现：按行分类 OpenOCD telnet 输出。

#include "TelnetParser.h"

#include <string_view>

#include "core/util/ErrorCodes.h"

namespace sixer::dal {

    namespace {
        /// @brief 检查一行是否为 OpenOCD 错误行。
        /// @return true 表示该行是错误/异常输出。
        bool IsErrorLine(const std::string_view line) {
            // "Error:" 前缀 — OpenOCD 标准错误格式。
            if (line.starts_with("Error:"))
                return true;
            // "Timed out" — 超时（可能无 Error: 前缀）。
            if (line.find("Timed out") != std::string_view::npos)
                return true;
            // "invalid command" — 无效命令名。
            if (line.find("invalid command") != std::string_view::npos)
                return true;
            return false;
        }

        /// @brief 检测 OpenOCD 提示符行（行首为 '>' 的交互提示）。
        bool IsPromptLine(const std::string_view line) {
            // ponytail: 简单的首字符检测。复杂提示符（如 "(gdb)"）S6 再加。
            return !line.empty() && line[0] == '>';
        }
    } // namespace

    Result<TelnetResponse> TelnetOutputParser::Parse(std::string_view raw) {
        // 空输入：telnet read 本身失败（超时/连接断开），非命令返回空。
        if (raw.empty())
            return Result<TelnetResponse>::Fail(kErrTimeout, "empty telnet response");

        TelnetResponse resp;
        resp.ok = true;
        resp.code = 0; // 成功时 code 明确置 0（避免依赖默认值）

        std::string out_buf;
        std::string err_buf;
        bool has_error = false;

        // 逐行分类：空行跳过（OpenOCD 输出含空行分隔）。
        size_t pos = 0;
        while (pos < raw.size()) {
            const size_t nl = raw.find('\n', pos);
            const auto line_end = (nl == std::string_view::npos) ? raw.size() : nl;
            auto line = raw.substr(pos, line_end - pos);

            // 去除行尾 '\r'（Windows 风格 \r\n）。
            if (!line.empty() && line.back() == '\r')
                line.remove_suffix(1);

            if (!line.empty() && !IsPromptLine(line)) {
                if (IsErrorLine(line)) {
                    has_error = true;
                    if (!err_buf.empty()) err_buf += '\n';
                    err_buf.append(line);
                } else {
                    if (!out_buf.empty()) out_buf += '\n';
                    out_buf.append(line);
                }
            }

            pos = (nl == std::string_view::npos) ? raw.size() : nl + 1;
        }

        resp.output = std::move(out_buf);
        resp.error_text = std::move(err_buf);

        if (has_error) {
            resp.ok = false;
            // 根据错误内容映射错误码。
            const auto& err = resp.error_text;
            if (err.find("couldn't open") != std::string::npos ||
                err.find("can't open") != std::string::npos)
                resp.code = kErrImageInvalid;          // -3001，镜像文件无法打开
            else if (err.find("Timed out") != std::string::npos)
                resp.code = kErrTimeout;               // -1002，超时
            else if (err.find("invalid command") != std::string::npos)
                resp.code = kRpcMethodNotFound;        // -32601，无效命令
            else if (err.find("checksum") != std::string::npos ||
                     err.find("verify") != std::string::npos)
                resp.code = kErrVerifyMismatch;        // -3002，校验失败
            else
                resp.code = kErrAssertion;             // -6001，未分类错误
        }

        return Result<TelnetResponse>::Ok(std::move(resp));
    }

} // namespace sixer::dal
