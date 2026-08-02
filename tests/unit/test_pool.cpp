// ThreadPool 任务执行 + Strand 串行化。
#include "core/util/Strand.h"
#include "core/util/ThreadPool.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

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
    // ThreadPool：全部任务执行
    {
        sixer::util::ThreadPool pool(4);
        std::atomic<int> done{0};
        constexpr int kNum = 1000;
        for (int i = 0; i < kNum; ++i)
            pool.Submit([&] { done.fetch_add(1, std::memory_order_relaxed); });
        CHECK(WaitUntil([&] { return done.load() == kNum; }));
    }
    // ThreadPool 析构时等待未完成任务
    {
        std::atomic<int> done{0};
        {
            sixer::util::ThreadPool pool(2);
            for (int i = 0; i < 50; ++i)
                pool.Submit([&] { done.fetch_add(1, std::memory_order_relaxed); });
        }
        CHECK(done.load() == 50);
    }
    // Strand：严格串行
    {
        sixer::util::ThreadPool pool(4);
        sixer::util::Strand strand(pool);
        std::atomic<int> active{0};
        std::atomic<int> violation{0};
        std::atomic<int> done{0};
        auto task = [&] {
            if (active.fetch_add(1, std::memory_order_acq_rel) != 0)
                violation.store(1, std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            active.fetch_sub(1, std::memory_order_acq_rel);
            done.fetch_add(1, std::memory_order_relaxed);
        };
        for (int i = 0; i < 50; ++i) strand.Post(task);
        CHECK(WaitUntil([&] { return done.load() == 50; }));
        CHECK(violation.load() == 0);
        CHECK(active.load() == 0);
    }
    // Strand::Wrap：包装函数经 strand 串行执行
    {
        sixer::util::ThreadPool pool(4);
        sixer::util::Strand strand(pool);
        std::atomic<int> done{0};
        auto wrapped = strand.Wrap([&] { done.fetch_add(1, std::memory_order_relaxed); });
        for (int i = 0; i < 20; ++i) wrapped();
        CHECK(WaitUntil([&] { return done.load() == 20; }));
    }

    if (failures == 0) {
        std::printf("test_pool: PASS\n");
        return 0;
    }
    std::fprintf(stderr, "test_pool: %d failure(s)\n", failures);
    return 1;
}
