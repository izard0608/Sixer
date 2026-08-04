// S1 验收：Result 检查语义、错误码、错误序列化到 JSON（IMPLEMENTATION.md §3.3）。
#include "core/util/Error.h"
#include "core/util/ErrorCodes.h"

#include <cstdio>
#include <memory>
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
    // Ok 路径
    {
        auto r = sixer::Result<int>::Ok(42);
        CHECK(r.IsOk());
        CHECK(r.Value() == 42);
        CHECK(r.TakeValue() == 42);
    }
    // Fail 路径（code + message）
    {
        auto r = sixer::Result<int>::Fail(sixer::kErrBufferOverflow, "ring full");
        CHECK(!r.IsOk());
        CHECK(!r);
        CHECK(r.GetError().code == -4002);
        CHECK(r.GetError().message == "ring full");
    }
    // Fail + 结构化 data（nlohmann API）
    {
        Json data;
        data["sector"] = 12;
        data["expected"] = "0xAB";
        auto r = sixer::Status::Fail(sixer::kErrVerifyMismatch, "mismatch", data);
        CHECK(!r.IsOk());
        CHECK(r.GetError().data["sector"] == Json(12));
        CHECK(r.GetError().data["expected"] == Json("0xAB"));
    }
    // Err::Ok
    {
        auto r = sixer::Status::Ok();
        CHECK(r.IsOk());
    }
    // 错误码常量表抽查（Google 风格 kPascalCase）
    CHECK(sixer::kRpcParseError == -32700);
    CHECK(sixer::kErrOpenocdStart == -1001);
    CHECK(sixer::kErrTimeout == -1002);
    CHECK(sixer::kErrTargetNotConnected == -2001);
    CHECK(sixer::kErrVerifyMismatch == -3002);
    CHECK(sixer::kErrBufferOverflow == -4002);
    CHECK(sixer::kErrNotImplemented == -6002);

    // 错误序列化到 JSON（RPC 边界形态）
    {
        auto r = sixer::Result<int>::Fail(sixer::kErrBufferOverflow, "overflow");
        std::string dumped = r.GetError().ToJson().dump();
        CHECK(dumped.find("\"code\":-4002") != std::string::npos);
        CHECK(dumped.find("\"message\":\"overflow\"") != std::string::npos);
    }
    // 错误序列化（带 data）
    {
        Json data;
        data["sector"] = 12;
        sixer::Error e(sixer::kErrVerifyMismatch, "mismatch", data);
        std::string dumped = e.ToJson().dump();
        CHECK(dumped.find("\"code\":-3002") != std::string::npos);
    }
    // 移动语义
    {
        auto r = sixer::Result<std::unique_ptr<int>>::Ok(std::make_unique<int>(7));
        CHECK(r.IsOk());
        auto p = r.TakeValue();
        CHECK(*p == 7);
    }
    // const 访问
    {
        const auto r = sixer::Result<int>::Ok(1);
        CHECK(r.Value() == 1);
    }

    if (failures == 0) {
        std::printf("test_error: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_error: %d failure(s)\n", failures);
    return 1;
}
