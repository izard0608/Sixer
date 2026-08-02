// 基准：TopicBus 发布/派发吞吐（PERFORMANCE.md §4：EventBus 必须带 benchmark）。
// 模拟 trace 数据路径：32B 载荷包。
#include "core/util/TopicBus.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;

struct Packet {
    uint64_t ts;
    uint8_t port;
    uint8_t len;
    uint8_t pad[6];
    uint32_t data[4];
};

static double MOpPerSec(size_t n, int64_t ns) {
    return static_cast<double>(n) * 1e6 / static_cast<double>(ns);
}
static double MBPerSec(size_t n, int64_t ns, size_t bytes) {
    return static_cast<double>(n) * static_cast<double>(bytes) * 1e3 / static_cast<double>(ns);
}

int main() {
    const size_t kN = 5'000'000;

    // 1) 无订阅者
    {
        sixer::util::TopicBus<Packet> bus(1 << 16);
        const size_t kWarm = kN / 10;
        for (size_t i = 0; i < kWarm; ++i) bus.Publish(Packet{uint64_t(i), 0, 0, {}, {}});
        const auto t0 = Clock::now();
        for (size_t i = 0; i < kN; ++i) bus.Publish(Packet{uint64_t(i), 0, 0, {}, {}});
        const auto t1 = Clock::now();
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
        std::printf("no-subscriber drop : %7.2f ns/op   %7.1f Mop/s\n",
                    static_cast<double>(ns) / kN, MOpPerSec(kN, ns));
        std::fflush(stdout);
    }
    // 2) 批量订阅者（batch=64）
    {
        sixer::util::TopicBus<Packet> bus(1 << 16);
        std::atomic<uint64_t> total{0};
        bus.SubscribeBatched(
            [&](const Packet*, size_t k) { total.fetch_add(k, std::memory_order_relaxed); }, 64);
        const size_t kWarm = kN / 10;
        const uint64_t kBase0 = bus.Dropped();
        for (size_t i = 0; i < kWarm; ++i) bus.Publish(Packet{uint64_t(i), 0, 0, {}, {}});
        while (total.load(std::memory_order_relaxed) + bus.Dropped() - kBase0 < kWarm)
            std::this_thread::yield();
        total.store(0, std::memory_order_relaxed);
        const uint64_t kBase = bus.Dropped();

        const auto t0 = Clock::now();
        for (size_t i = 0; i < kN; ++i) bus.Publish(Packet{uint64_t(i), 0, 0, {}, {}});
        const auto t1 = Clock::now();
        while (total.load(std::memory_order_relaxed) + bus.Dropped() - kBase < kN)
            std::this_thread::yield();
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
        std::printf("batched (batch=64) : %7.2f ns/op   %7.1f Mop/s   %7.1f MB/s   "
                    "delivered %5.1f%%\n",
                    static_cast<double>(ns) / kN, MOpPerSec(kN, ns),
                    MBPerSec(kN, ns, sizeof(Packet)),
                    100.0 * static_cast<double>(total.load()) / kN);
        std::fflush(stdout);
    }
    // 3) 逐包订阅者
    {
        sixer::util::TopicBus<Packet> bus(1 << 16);
        std::atomic<uint64_t> total{0};
        bus.Subscribe([&](const Packet&) { total.fetch_add(1, std::memory_order_relaxed); });
        const size_t kWarm = kN / 10;
        const uint64_t kBase0 = bus.Dropped();
        for (size_t i = 0; i < kWarm; ++i) bus.Publish(Packet{uint64_t(i), 0, 0, {}, {}});
        while (total.load(std::memory_order_relaxed) + bus.Dropped() - kBase0 < kWarm)
            std::this_thread::yield();
        total.store(0, std::memory_order_relaxed);
        const uint64_t kBase = bus.Dropped();

        const auto t0 = Clock::now();
        for (size_t i = 0; i < kN; ++i) bus.Publish(Packet{uint64_t(i), 0, 0, {}, {}});
        const auto t1 = Clock::now();
        while (total.load(std::memory_order_relaxed) + bus.Dropped() - kBase < kN)
            std::this_thread::yield();
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
        std::printf("per-packet cb       : %7.2f ns/op   %7.1f Mop/s   delivered %5.1f%%\n",
                    static_cast<double>(ns) / kN, MOpPerSec(kN, ns),
                    100.0 * static_cast<double>(total.load()) / kN);
        std::fflush(stdout);
    }
    // 4) 多生产者（4 线程，批量订阅）
    {
        sixer::util::TopicBus<Packet> bus(1 << 18);
        std::atomic<uint64_t> total{0};
        bus.SubscribeBatched(
            [&](const Packet*, size_t k) { total.fetch_add(k, std::memory_order_relaxed); }, 64);
        const size_t kPer = kN / 4;
        const size_t kWarm = kPer / 10;
        const uint64_t kBase0 = bus.Dropped();
        for (int t = 0; t < 4; ++t)
            for (size_t i = 0; i < kWarm; ++i) bus.Publish(Packet{uint64_t(i), 0, 0, {}, {}});
        while (total.load(std::memory_order_relaxed) + bus.Dropped() - kBase0 < kWarm * 4)
            std::this_thread::yield();
        total.store(0, std::memory_order_relaxed);
        const uint64_t kBase = bus.Dropped();

        const auto t0 = Clock::now();
        std::vector<std::thread> ths;
        for (int t = 0; t < 4; ++t)
            ths.emplace_back([&] {
                for (size_t i = 0; i < kPer; ++i) bus.Publish(Packet{uint64_t(i), 0, 0, {}, {}});
            });
        for (auto& th : ths) th.join();
        while (total.load(std::memory_order_relaxed) + bus.Dropped() - kBase < kN)
            std::this_thread::yield();
        const auto t1 = Clock::now();
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count();
        std::printf("4-producer batched : %7.2f ns/op   %7.1f Mop/s   delivered %5.1f%%\n",
                    static_cast<double>(ns) / kN, MOpPerSec(kN, ns),
                    100.0 * static_cast<double>(total.load()) / kN);
        std::fflush(stdout);
    }
    return 0;
}
