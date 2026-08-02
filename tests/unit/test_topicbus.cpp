// S1 验收：EventBus 顺序/批量/退订/满丢弃（IMPLEMENTATION.md §3.3）。
#include "core/util/TopicBus.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

template <typename P>
static bool WaitUntil(P pred, int ms = 8000) {
    const auto t0 = std::chrono::steady_clock::now();
    while (!pred()) {
        if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(ms))
            return false;
        std::this_thread::yield();
    }
    return true;
}

int main() {
    // 1) 单生产者 FIFO：严格保序
    {
        sixer::util::TopicBus<int> bus;
        std::vector<int> got;
        std::mutex m;
        bus.Subscribe([&](const int& v) {
            std::lock_guard<std::mutex> lk(m);
            got.push_back(v);
        });
        constexpr int kN = 1000;
        for (int i = 0; i < kN; ++i) bus.Publish(i);
        CHECK(WaitUntil([&] {
            std::lock_guard<std::mutex> lk(m);
            return got.size() == static_cast<size_t>(kN);
        }));
        std::lock_guard<std::mutex> lk(m);
        for (int i = 0; i < kN; ++i) CHECK(got[i] == i);
    }
    // 2) 批量订阅
    {
        sixer::util::TopicBus<int> bus;
        std::vector<int> all;
        std::mutex m;
        bus.SubscribeBatched(
            [&](const int* b, size_t n) {
                std::lock_guard<std::mutex> lk(m);
                for (size_t i = 0; i < n; ++i) all.push_back(b[i]);
            },
            16);
        constexpr int kN = 100;
        for (int i = 0; i < kN; ++i) bus.Publish(i);
        CHECK(WaitUntil([&] {
            std::lock_guard<std::mutex> lk(m);
            return all.size() == static_cast<size_t>(kN);
        }));
        std::lock_guard<std::mutex> lk(m);
        for (int i = 0; i < kN; ++i) CHECK(all[i] == i);
    }
    // 3) 退订
    {
        sixer::util::TopicBus<int> bus;
        std::atomic<int> count{0};
        auto id = bus.Subscribe([&](const int&) { count.fetch_add(1, std::memory_order_relaxed); });
        bus.Publish(1);
        CHECK(WaitUntil([&] { return count.load() == 1; }));
        bus.Unsubscribe(id);
        for (int i = 0; i < 100; ++i) bus.Publish(i);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        CHECK(count.load() == 1);
    }
    // 4) 多生产者
    {
        constexpr size_t kThreads = 4, kPer = 10000, kTotal = kThreads * kPer;
        sixer::util::TopicBus<uint64_t> bus(1 << 17);
        std::atomic<size_t> got{0};
        bus.Subscribe([&](const uint64_t&) { got.fetch_add(1, std::memory_order_relaxed); });
        std::vector<std::thread> ths;
        for (size_t t = 0; t < kThreads; ++t)
            ths.emplace_back([&] { for (size_t i = 0; i < kPer; ++i) bus.Publish(uint64_t(0)); });
        for (auto& th : ths) th.join();
        const uint64_t final_dropped = bus.Dropped();
        CHECK(WaitUntil([&] { return got.load() + final_dropped == kTotal; }));
        CHECK(got.load() + final_dropped == kTotal);
    }
    // 5) 无订阅者丢弃
    {
        sixer::util::TopicBus<int> bus;
        constexpr int kN = 1000;
        for (int i = 0; i < kN; ++i) bus.Publish(i);
        CHECK(bus.Dropped() == static_cast<uint64_t>(kN));
    }
    // 6) 环满丢弃
    {
        constexpr size_t kCap = 8;
        sixer::util::TopicBus<uint64_t> bus(kCap);
        std::atomic<uint64_t> got{0};
        bus.Subscribe([&](const uint64_t&) {
            got.fetch_add(1, std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        constexpr size_t kN = 100;
        for (size_t i = 0; i < kN; ++i) bus.Publish(static_cast<uint64_t>(i));
        CHECK(WaitUntil(
            [&] { return got.load() + bus.Dropped() == static_cast<uint64_t>(kN); }, 20000));
        CHECK(bus.Dropped() > 0);
    }
    // 7) 订阅 ID 唯一
    {
        sixer::util::TopicBus<int> bus;
        auto a = bus.Subscribe([](const int&) {});
        auto b = bus.Subscribe([](const int&) {});
        CHECK(a != b);
        CHECK(bus.SubscriberCount() == 2);
        bus.Unsubscribe(a);
        CHECK(bus.SubscriberCount() == 1);
    }
    // 8) 构造后立即销毁不崩溃
    {
        for (int i = 0; i < 100; ++i) {
            sixer::util::TopicBus<int> bus(16);
            bus.Subscribe([](const int&) {});
            for (int j = 0; j < 10; ++j) bus.Publish(j);
        }
    }

    if (failures == 0) {
        std::printf("test_topicbus: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_topicbus: %d failure(s)\n", failures);
    return 1;
}
