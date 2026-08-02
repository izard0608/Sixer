// 日志：spdlog 占位格式化、结构化字段、级别过滤。
#include "core/util/Log.h"

#include <cstdio>
#include <string>
#include <vector>

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

int main() {
    using sixer::log::Level;
    using sixer::log::Logger;

    {
        auto& lg = Logger::Instance();
        std::vector<sixer::log::Entry> entries;
        lg.SetSink([&](const sixer::log::Entry& e) { entries.push_back(e); });
        lg.SetLevel(Level::kDebug);

        lg.Logf(Level::kInfo, "flash", "write sector {}", 3);
        nlohmann::json data;
        data["lost"] = 42;
        lg.Log(Level::kWarn, "trace", "overflow", data);

        CHECK(entries.size() == 2);
        CHECK(entries[0].level == Level::kInfo);
        CHECK(entries[0].scope == "flash");
        CHECK(entries[0].msg == "write sector 3");
        CHECK(entries[0].ts > 0);
        CHECK(entries[1].level == Level::kWarn);
        CHECK(entries[1].scope == "trace");
        CHECK(entries[1].msg == "overflow");
        CHECK(entries[1].data["lost"] == nlohmann::json(42));

        // 级别过滤
        entries.clear();
        lg.SetLevel(Level::kError);
        lg.Logf(Level::kInfo, "flash", "filtered");
        lg.Logf(Level::kDebug, "flash", "also filtered");
        CHECK(entries.empty());
        lg.Log(Level::kError, "dal", "kept");
        CHECK(entries.size() == 1);
        CHECK(entries[0].level == Level::kError);

        // 宏族可编译
        SIXER_LOGI("flash", "macro info {}", 1);
        SIXER_LOGW("dal", "macro warn");
        CHECK(entries.size() == 1);

        lg.SetSink({});
        lg.SetLevel(Level::kInfo);
    }

    if (failures == 0) {
        std::printf("test_log: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_log: %d failure(s)\n", failures);
    return 1;
}
