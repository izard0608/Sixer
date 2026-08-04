#pragma once
/// @file ThreadPool.h
/// @brief 固定工作线程池。
///
/// 构造时按指定数量创建工作线程，通过 Submit 提交任务到共享 FIFO 队列，工作线程
/// 竞争取出并执行。析构时等待所有已提交任务完成后退出。
///
/// 使用示例：
/// @code
///   ThreadPool pool(4);
///   pool.Submit([] { doWork(); });
/// @endcode
///
/// @note 提交的任务不得抛出异常（-fno-exceptions 下抛即 std::terminate）。

// ponytail: 单一全局队列 + 单一互斥体。若吞吐量实测不足，升级为无锁 work-stealing
// 池（如 asio 的 io_context 多线程模式）。

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace sixer::util {

    /// @brief 固定大小的工作线程池。
    ///
    /// 构造时创建 N 个线程（默认 hardware_concurrency），每个线程循环从共享队列中取任务执行。
    /// 提交的任务不得抛出异常（-fno-exceptions 下抛即 std::terminate）。
    ///
    /// 析构时设置停止标志 → notify_all → join 所有工作线程，确保未完成任务继续执行完毕。
    class ThreadPool {
    public:
        /// @brief 创建工作线程池。
        /// @param threads 线程数。0（默认）表示取 std::thread::hardware_concurrency()。
        explicit ThreadPool(size_t threads = 0) {
            if (threads == 0)
                threads = std::max<size_t>(1, std::thread::hardware_concurrency());
            workers_.reserve(threads);
            for (size_t i = 0; i < threads; ++i)
                workers_.emplace_back([this] {
                    WorkerLoop();
                });
        }

        /// @brief 停止并等待所有工作线程退出。
        /// @note 析构时队列中剩余的任务仍会被处理（线程仅在队列空且 stop_ 置位时退出）。
        ~ThreadPool() {
            {
                std::lock_guard<std::mutex> lk(mutex_);
                stop_ = true;
            }
            cv_.notify_all();
            for (auto& t : workers_)
                t.join();
        }

        ThreadPool(const ThreadPool&) = delete;
        ThreadPool& operator=(const ThreadPool&) = delete;

        /// @brief 提交一个任务到线程池队列。
        /// @param fn 无参数、无返回值的可调用对象。不得抛出异常。
        /// @note 线程安全，可跨线程并发调用。
        void Submit(std::function<void()> fn) {
            {
                std::lock_guard<std::mutex> lk(mutex_);
                queue_.push_back(std::move(fn));
            }
            cv_.notify_one();
        }

        /// @brief 返回当前队列中待处理任务的数量（近似值，调用返回后即可能变化）。
        size_t Pending() const {
            std::lock_guard<std::mutex> lk(mutex_);
            return queue_.size();
        }

    private:
        /// @brief 工作线程主循环：阻塞等待 → 取任务 → 执行 → 循环。
        ///
        /// 停止条件：stop_ == true 且队列为空（确保所有已提交任务被处理）。
        void WorkerLoop() {
            for (;;) {
                std::function<void()> fn;
                {
                    std::unique_lock<std::mutex> lk(mutex_);
                    cv_.wait(lk, [&] {
                        return stop_ || !queue_.empty();
                    });
                    if (stop_ && queue_.empty())
                        return;
                    fn = std::move(queue_.front());
                    queue_.pop_front();
                }
                fn();
            }
        }

        /// @brief 工作线程列表，每个线程运行 WorkerLoop。
        std::vector<std::thread> workers_;
        /// @brief 共享任务队列（FIFO 双端队列）。
        std::deque<std::function<void()>> queue_;
        /// @brief 保护 queue_、stop_ 的互斥体（mutable 支持 Pending() const）。
        mutable std::mutex mutex_;
        /// @brief 任务可用/线程停止的条件变量。
        std::condition_variable cv_;
        /// @brief 停止标记，true 时工作线程在队列空后退出。
        bool stop_ = false;
    };

} // namespace sixer::util
