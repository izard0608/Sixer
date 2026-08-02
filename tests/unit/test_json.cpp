// Json 值类型（nlohmann::json）：构造、嵌套、序列化、转义、查找。
#include "core/util/Error.h"   // 提供 using Json = nlohmann::json

#include <cstdio>
#include <string>

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

using Json = sixer::Json;

int main() {
    // null / bool / 数值
    {
        Json nul;
        CHECK(nul.is_null());
        CHECK(nul.dump() == "null");

        Json b(true);
        CHECK(b.is_boolean() && b.get<bool>());
        CHECK(b.dump() == "true");

        Json i(12);
        CHECK(i.is_number_integer() && i.get<int64_t>() == 12);
        CHECK(i.dump() == "12");

        Json d(1.5);
        CHECK(d.is_number_float() && d.get<double>() == 1.5);
        CHECK(d.dump() == "1.5");

        Json big(int64_t{1} << 40);
        CHECK(big.dump() == std::to_string(int64_t{1} << 40));
    }
    // 字符串 + 转义
    {
        Json s("a\"b\nc");
        CHECK(s.is_string());
        CHECK(s.dump() == "\"a\\\"b\\nc\"");

        Json t("tab\there");
        CHECK(t.dump() == "\"tab\\there\"");
    }
    // 对象 + 嵌套数组 + 查找
    {
        Json j;
        j["sector"] = 12;
        j["addr"] = "0x08001234";
        j["ok"] = true;
        Json arr = Json::array();
        arr.push_back(1);
        arr.push_back("two");
        j["list"] = arr;

        CHECK(j.is_object());
        CHECK(j["sector"] == Json(12));
        CHECK(j["ok"] == Json(true));
        std::string dumped = j.dump();
        CHECK(dumped.find("\"addr\":\"0x08001234\"") != std::string::npos);
        CHECK(dumped.find("\"list\":[1,\"two\"]") != std::string::npos);

        CHECK(j.contains("addr"));
        CHECK(j["addr"].get<std::string>() == "0x08001234");
        CHECK(!j.contains("missing"));
    }
    // 类型判定
    {
        Json j(5);
        CHECK(j.is_number_integer() && !j.is_string() && !j.is_object());
    }
    // 相等性
    {
        CHECK(Json(1) == Json(1));
        CHECK(Json(1) != Json(2));
        Json a;
        a["k"] = "v";
        Json b;
        b["k"] = "v";
        CHECK(a == b);
    }

    if (failures == 0) {
        std::printf("test_json: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_json: %d failure(s)\n", failures);
    return 1;
}
