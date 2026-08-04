// S2.1 验收：TelnetOutputParser 对 golden 样本全部解析正确（IMPLEMENTATION.md §4.2）。
#include "core/dal/TelnetParser.h"

#include <cstdio>
#include <string>

#include "core/util/ErrorCodes.h"

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

int main() {
    using sixer::dal::TelnetOutputParser;
    using sixer::dal::TelnetResponse;

    // 1) 空输入 → 解析失败（超时）
    {
        auto r = TelnetOutputParser::Parse("");
        CHECK(!r.IsOk());
        CHECK(r.GetError().code == sixer::kErrTimeout);
    }

    // 2) flash info 成功输出（golden: flash_info.txt）
    {
        const char* raw =
            "#0 : stm32f1x at 0x08000000, size 0x00020000, buswidth 0, chipwidth 0\n"
            "\t#  0: 0x00000000, size 0x00000400, buswidth 0, chipwidth 0\n"
            "\t#  1: 0x00000400, size 0x00000400, buswidth 0, chipwidth 0\n";
        auto r = TelnetOutputParser::Parse(raw);
        CHECK(r.IsOk());
        const auto& resp = r.Value();
        CHECK(resp.ok);
        CHECK(resp.code == 0);
        CHECK(resp.output.find("stm32f1x") != std::string::npos);
        CHECK(resp.error_text.empty());
    }

    // 3) program 成功输出（golden: program_ok.txt）
    {
        const char* raw =
            "target halted due to debug-request, current mode: Thread\n"
            "xPSR: 0x01000000 pc: 0x08001234 msp: 0x20001000\n"
            "** Programming Started **\n"
            "auto erase enabled\n"
            "wrote 131072 bytes from file build/demo.elf in 3.124563s (40.967 KiB/s)\n"
            "** Programming Finished **\n"
            "** Verify Started **\n"
            "verified 129844 bytes in 0.563241s (225.097 KiB/s)\n"
            "** Verified OK **\n"
            "shutdown command invoked\n";
        auto r = TelnetOutputParser::Parse(raw);
        CHECK(r.IsOk());
        const auto& resp = r.Value();
        CHECK(resp.ok);
        CHECK(resp.code == 0);
        CHECK(resp.output.find("Verified OK") != std::string::npos);
        CHECK(resp.error_text.empty());
    }

    // 4) program 失败：文件无法打开（golden: program_fail.txt）
    {
        const char* raw =
            "target halted due to debug-request, current mode: Thread\n"
            "xPSR: 0x01000000 pc: 0x08001234 msp: 0x20001000\n"
            "** Programming Started **\n"
            "Error: couldn't open file build/demo.elf\n";
        auto r = TelnetOutputParser::Parse(raw);
        CHECK(r.IsOk());                              // 解析成功
        const auto& resp = r.Value();
        CHECK(!resp.ok);                               // 但命令失败
        CHECK(resp.code == sixer::kErrImageInvalid);   // -3001
        CHECK(resp.error_text.find("couldn't open") != std::string::npos);
        CHECK(resp.output.find("target halted") != std::string::npos);
    }

    // 5) halt 成功输出（golden: halt.txt）
    {
        const char* raw =
            "target halted due to debug-request, current mode: Thread\n"
            "xPSR: 0x01000000 pc: 0x08000456 msp: 0x20002000\n";
        auto r = TelnetOutputParser::Parse(raw);
        CHECK(r.IsOk());
        const auto& resp = r.Value();
        CHECK(resp.ok);
        CHECK(resp.output.find("pc: 0x08000456") != std::string::npos);
    }

    // 6) 超时错误（golden: error_timeout.txt）
    {
        const char* raw =
            "Error: Timed out after 30000 ms waiting for target halt\n";
        auto r = TelnetOutputParser::Parse(raw);
        CHECK(r.IsOk());
        const auto& resp = r.Value();
        CHECK(!resp.ok);
        CHECK(resp.code == sixer::kErrTimeout);        // -1002
        CHECK(resp.error_text.find("Timed out") != std::string::npos);
    }

    // 7) 无效命令
    {
        const char* raw = "invalid command name 'flahs'\n";
        auto r = TelnetOutputParser::Parse(raw);
        CHECK(r.IsOk());
        const auto& resp = r.Value();
        CHECK(!resp.ok);
        CHECK(resp.code == sixer::kRpcMethodNotFound);  // -32601
    }

    // 8) 校验失败
    {
        const char* raw =
            "** Verify Started **\n"
            "Error: verify failed at sector 12, expected 0xAB got 0xCD\n";
        auto r = TelnetOutputParser::Parse(raw);
        CHECK(r.IsOk());
        const auto& resp = r.Value();
        CHECK(!resp.ok);
        CHECK(resp.code == sixer::kErrVerifyMismatch);  // -3002
    }

    // 9) Windows 风格换行符 \r\n
    {
        const char* raw = "target halted due to debug-request\r\nxPSR: 0x01000000\r\n";
        auto r = TelnetOutputParser::Parse(raw);
        CHECK(r.IsOk());
        CHECK(r.Value().ok);
        CHECK(r.Value().output.find("\r") == std::string::npos); // \r 已去除
    }

    // 10) 尾部提示符行应被过滤（OpenOCD 交互模式末尾可能有 '>'）
    {
        const char* raw = "#0 : stm32f1x at 0x08000000\n>\n";
        auto r = TelnetOutputParser::Parse(raw);
        CHECK(r.IsOk());
        CHECK(r.Value().ok);
        CHECK(r.Value().output.find("stm32f1x") != std::string::npos);
        CHECK(r.Value().output.find('>') == std::string::npos); // '>' 已过滤
    }

    // 11) reset halt 成功输出（golden: reset_halt.txt）
    {
        const char* raw =
            "target halted due to debug-request, current mode: Thread\n"
            "xPSR: 0x01000000 pc: 0x08000000 msp: 0x20005000\n";
        auto r = TelnetOutputParser::Parse(raw);
        CHECK(r.IsOk());
        const auto& resp = r.Value();
        CHECK(resp.ok);
        CHECK(resp.code == 0);
        CHECK(resp.output.find("pc: 0x08000000") != std::string::npos);
        CHECK(resp.error_text.empty());
    }

    if (failures == 0) {
        std::printf("test_telnet_parser: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_telnet_parser: %d failure(s)\n", failures);
    return 1;
}
