#pragma once
/// @file Strand.h
/// @brief 串行化执行器 — 同一 Strand 上 Post 的任务严格按 FIFO 顺序串行执行。
///
/// 使用示例：
/// @code
///   ThreadPool pool(4);
///   Strand strand(pool);
///   strand.Post([] { step1(); });
///   strand.Post([] { step2(); }); // step2 必在 step1 之后执行
///   auto wrapped = strand.Wrap([] { do_work(); });
///   pool.Submit(wrapped);         // 经 Strand 串行化
/// @endcode
///
/// @note 任务内阻塞会占住 ThreadPool 工作线程（非协程模型）。

#include <deque>
#include <functional>
#include <mutex>
#include <utility>

#include "ThreadPool.h"

namespace sixer::util {

    /// @brief 串行化执行器：绑定一个 ThreadPool，所有任务在该池上按序执行。
    class Strand {
    public:
        // Post 追加到队列；若队列原为空则向 ThreadPool 提交 Drain。
        // Drain 持锁取任务→解锁执行→循环；执行期间不持锁，新 Post 直接入队无需重新提交。

        /// @brief 创建 Strand，绑定指定线程池。
        /// @param pool 任务实际执行所在的线程池引用，生命周期必须长于本 Strand。
        explicit Strand(ThreadPool& pool) :
            pool_(pool) {}

        /// @brief 排队执行任务，保证与本 Strand 上其他任务的串行顺序。
        /// @param fn 待执行的可调用对象。
        /// @note 线程安全，可跨线程调用。
        void Post(std::function<void()> fn) {
            bool kick = false;
            {
                std::lock_guard<std::mutex> lk(mutex_);
                queue_.push_back(std::move(fn));
                if (!running_) {
                    running_ = true;
                    kick = true;
                }
            }
            if (kick)
                pool_.Submit([this] {
                    Drain();
                });
        }

        /// @brief 返回一个包装函数：调用该包装函数即等价于 strand.Post(fn)。
        ///
        /// 典型用法是将包装函数提交给 ThreadPool 或传递给其他异步接口，
        /// 以确保 fn 永远在 Strand 的串行上下文中执行。
        ///
        /// @param fn 待包装的可调用对象。
        /// @return std::function<void()>，调用时触发 Post(std::move(fn))。
        template <typename Fn>
        std::function<void()> Wrap(Fn fn) {
            return [this, fn = std::move(fn)]() mutable {
                Post(std::move(fn));
            };
        }

    private:
        // 从队列头部不断取任务执行直到空。加锁仅在取任务瞬间，
        // 新 Post 任务能在当前循环中被消费而无需重新提交 ThreadPool。
        void Drain() {
            for (;;) {
                std::function<void()> fn;
                {
                    std::lock_guard<std::mutex> lk(mutex_);
                    if (queue_.empty()) {
                        running_ = false;
                        return;
                    }
                    fn = std::move(queue_.front());
                    queue_.pop_front();
                }
                fn();
            }
        }

        ThreadPool& pool_;                             // 绑定的线程池引用
        std::mutex mutex_;                             // 保护 queue_ 和 running_
        std::deque<std::function<void()>> queue_;      // FIFO 任务队列
        bool running_ = false;                         // 当前是否有 Drain 正在执行
    };

} // namespace sixer::util
