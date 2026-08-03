#pragma once
/// @file Strand.h
/// @brief 串行化执行器 — asio::strand 语义的轻量实现。
///
/// 同一 Strand 上通过 Post 提交的任务严格按 FIFO 顺序串行执行，不会并发。
/// 用于同模块内操作排队（IMPLEMENTATION.md §3.1），如 FlashController 的状态变更。
///
/// @note 任务内阻塞会占住执行该任务的 ThreadPool 工作线程（非协程模型）。
/// @note 本实现非 asio 的完整 strand（不含 executor 语义、dispatch/post 双路径），
///   仅提供"排队 + 串行"核心语义。

#include <deque>
#include <functional>
#include <mutex>
#include <utility>

#include "ThreadPool.h"

namespace sixer::util {

    /// @brief 串行化执行器：绑定一个 ThreadPool，所有任务在该池上按序执行。
    ///
    /// 工作原理：
    /// - Post 将任务追加到内部队列（持锁），若此前队列为空（无正在 Drain 的任务），
    ///   则向绑定的 ThreadPool 提交一个 Drain 任务。
    /// - Drain 循环从队列中逐一取出任务并执行，直到队列为空。
    /// - 在 Drain 执行期间，新 Post 的任务被追加到队列尾部，当前 Drain 会继续消费，
    ///   无需重新提交。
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
    class Strand {
    public:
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
        /// @brief 队列排出循环：从队列头部不断取出任务执行，直到队列为空。
        ///
        /// 执行期间持锁仅在取出任务瞬间（锁 → 取 → 解锁 → 执行 → 锁 → 取下一条），
        /// 因此新 Post 的任务能在当前循环中被消费而无需重新向 ThreadPool 提交。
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

        /// @brief 绑定的线程池引用。
        ThreadPool& pool_;
        /// @brief 保护 queue_ 和 running_ 的互斥体。
        std::mutex mutex_;
        /// @brief FIFO 任务队列。
        std::deque<std::function<void()>> queue_;
        /// @brief 当前是否有 Drain 正在执行。
        bool running_ = false;
    };

} // namespace sixer::util
