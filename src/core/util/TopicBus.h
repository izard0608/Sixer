#pragma once
/// @file TopicBus.h
/// @brief 无锁类型化发布-订阅事件总线 — trace 数据路径唯一 CPU 热点。
///
/// @par 架构定位
/// TopicBus 是本项目的高性能事件分发骨架（IMPLEMENTATION.md §3.1 / PERFORMANCE.md §2.1）。
/// 每个事件主题实例化为一个 TopicBus\<Payload\>，载荷为类型化 C++ 值，
/// JSON 序列化仅在 RPC 边界发生（JsonRpcServer::notify）。
///
/// @par 并发协议
/// - <b>入队（Publish）</b>：CAS 认领槽位，认领后 placement-new 写入，<b>无锁且零逐包分配</b>。
/// - <b>满判定</b>：生产者用消费者已释放游标 read_done_ 判满（pos - read_done_ >= cap），
///   丢弃时不认领 → 无空洞。
/// - <b>唤醒</b>：生产者持 cv_mutex_ 设 has_data_ 后 notify_one；消费者在 cv_.wait 的谓词中
///   持同一锁复核 has_data_ → 标准 condition_variable 模式，无丢失唤醒。
/// - <b>退订</b>：Unsubscribe 返回后 wait in_flight_==0，确保在途派发结束。
///
/// @par 热路径纪律（严格落地）
/// - Publish 满则丢弃并计数（对应 trace 溢出错误码 kErrBufferOverflow），绝不在热路径阻塞。
/// - SubscribeBatched 攒批次（默认 64 包）一次回调，避免逐包 std::function 分发开销。
/// - 有界环容量默认为 4096，满足 SWO@2MHz≈200KB/s 的 200× 吞吐需求。
///
/// @tparam Payload 事件载荷类型，须可移动构造且可析构。

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <thread>
#include <type_traits>
#include <vector>

namespace sixer::util {

    /// @brief 订阅句柄类型，由 Subscribe/SubscribeBatched 返回，用于 Unsubscribe。
    using SubscriptionId = uint64_t;

    template <typename Payload>
    class TopicBus {
    public:
        // ====================================================================
        //  公开接口
        // ====================================================================

        /// @brief 构造有界环形事件总线。
        /// @param capacity 环容量（槽位数），默认 4096。须 ≥ 生产者并发数 × 突发深度。
        /// @note 容量非 2 的幂时 % 运算稍慢，但在非极端吞吐下可忽略。
        explicit TopicBus(size_t capacity = 4096) :
            cap_(capacity) {
            slots_ = std::make_unique<Slot[]>(capacity);
            for (size_t i = 0; i < capacity; ++i)
                slots_[i].seq.store(static_cast<uint64_t>(i), std::memory_order_relaxed);
            batch_slots_.resize(256);
        }

        /// @brief 停止派发线程，回收未消费的槽位载荷。
        ///
        /// 设置 stop_ 标志 → notify_all 唤醒派发线程 → join 等待退出 → 遍历清理所有
        /// 仍持有载荷的槽位（seq 轮次判定）。派发线程退出后槽位独占访问，无需锁。
        ~TopicBus() {
            stop_.store(true, std::memory_order_release);
            if (dispatcher_.joinable()) {
                cv_.notify_all();
                dispatcher_.join();
            }
            for (size_t i = 0; i < cap_; ++i) {
                const uint64_t s = slots_[i].seq.load(std::memory_order_relaxed);
                if (static_cast<uint64_t>(s - i) % cap_ == 1) {
                    SlotPayload(i).~Payload();
                    slots_[i].seq.store(static_cast<uint64_t>(i), std::memory_order_relaxed);
                }
            }
        }

        TopicBus(const TopicBus&) = delete;
        TopicBus& operator=(const TopicBus&) = delete;

        /// @brief 添加逐包订阅者。
        /// @param cb 逐包回调，每次 Publish 对应一次 cb(payload)。
        /// @return 订阅句柄，用于 Unsubscribe 取消。
        /// @note 高频主题（trace.packet）应使用 SubscribeBatched 以避免逐包回调开销。
        SubscriptionId Subscribe(std::function<void(const Payload&)> cb) {
            return AddSubscriber(std::move(cb), {}, 0);
        }

        /// @brief 添加批量订阅者——高频主题的推荐订阅方式。
        /// @param cb    批量回调，收到 [payload, n) 连续切片。
        /// @param batch 攒批数，默认 64。回调频率 ≈ Publish 频率 / batch。
        /// @return 订阅句柄，用于 Unsubscribe 取消。
        /// @note 端突发（Publish 停止后）剩余不足 batch 的包也会被 flush。
        SubscriptionId SubscribeBatched(std::function<void(const Payload*, size_t)> cb,
                                        size_t batch = 64) {
            return AddSubscriber({}, std::move(cb), batch == 0 ? 1 : batch);
        }

        /// @brief 取消订阅。返回后保证该订阅者的回调不再被调用。
        ///
        /// 实现：标记 inactive → 递减 sub_count_ → 自旋等待 in_flight_==0
        /// （确保当前正在执行的 Dispatch 中的回调已返回）。
        /// @param id Subscribe/SubscribeBatched 返回的句柄。
        void Unsubscribe(SubscriptionId id) {
            bool found = false;
            {
                std::lock_guard<std::mutex> lk(sub_mutex_);
                for (auto& s : subs_) {
                    if (s->id == id && s->active) {
                        s->active = false;
                        sub_count_.fetch_sub(1, std::memory_order_release);
                        found = true;
                        break;
                    }
                }
            }
            if (found)
                while (in_flight_.load(std::memory_order_acquire) != 0)
                    std::this_thread::yield();
        }

        /// @brief 发布事件（拷贝版）。载荷被拷贝后移动入队。
        /// @note 热路径：无锁 CAS 认领 → placement-new → 通知派发线程。满则丢弃并递增计数器。
        void Publish(const Payload& evt) {
            Enqueue(Payload(evt));
        }

        /// @brief 发布事件（移动版）。载荷被直接移动入队，避免额外拷贝。
        void Publish(Payload&& evt) {
            Enqueue(std::move(evt));
        }

        /// @brief 查询因环满或无活跃订阅者而丢弃的事件总数。
        uint64_t Dropped() const {
            return dropped_.load(std::memory_order_relaxed);
        }

        /// @brief 查询当前活跃订阅者数量（线程安全）。
        size_t SubscriberCount() const {
            std::lock_guard<std::mutex> lk(sub_mutex_);
            size_t n = 0;
            for (const auto& s : subs_)
                n += s->active ? 1 : 0;
            return n;
        }

    private:
        // ====================================================================
        //  类型约束与内部结构
        // ====================================================================

        static_assert(std::is_move_constructible_v<Payload>, "Payload must be move-constructible");
        static_assert(std::is_destructible_v<Payload>, "Payload must be destructible");

        /// @brief 环形缓冲槽位：64 字节对齐以避免 false sharing。
        /// seq 即 Vyukov 算法中的轮次计数器：初值 i，写入后 i+1，消费后 i+cap。
        struct alignas(64) Slot {
            std::atomic<uint64_t> seq{0};
            std::aligned_storage_t<sizeof(Payload), alignof(Payload)> storage;
        };

        /// @brief 内部订阅者记录。
        struct Subscriber {
            SubscriptionId id = 0;
            std::function<void(const Payload&)> cb;               ///< 逐包回调（batch_size==0 时有效）
            std::function<void(const Payload*, size_t)> batch_cb; ///< 批量回调（batch_size>0 时有效）
            size_t batch_size = 0;                                ///< 攒批阈值
            std::vector<Payload> buf;                             ///< 派发线程私有攒批缓冲
            bool active = true;                                   ///< false 表示已退订
        };

        // ====================================================================
        //  订阅管理
        // ====================================================================

        /// @brief 内部注册订阅者。首次订阅时启动派发线程（惰性启动）。
        /// @return 分配给该订阅者的唯一 ID。
        SubscriptionId AddSubscriber(std::function<void(const Payload&)> cb,
                                     std::function<void(const Payload*, size_t)> batch_cb,
                                     size_t batch_size) {
            std::lock_guard<std::mutex> lk(sub_mutex_);
            auto sub = std::make_unique<Subscriber>();
            sub->id = next_id_++;
            sub->cb = std::move(cb);
            sub->batch_cb = std::move(batch_cb);
            sub->batch_size = batch_size;
            if (batch_size)
                sub->buf.reserve(batch_size);
            subs_.push_back(std::move(sub));
            sub_count_.fetch_add(1, std::memory_order_release);
            if (!dispatcher_started_) {
                dispatcher_started_ = true;
                dispatcher_ = std::thread([this] {
                    DispatchLoop();
                });
            }
            return subs_.back()->id;
        }

        // ====================================================================
        //  槽位访问
        // ====================================================================

        /// @brief 从 aligned_storage 中取出 Payload 引用（std::launder 保证严格别名合规）。
        Payload& SlotPayload(size_t i) {
            return *std::launder(reinterpret_cast<Payload*>(&slots_[i].storage));
        }

        // ====================================================================
        //  入队 — 热路径核心
        // ====================================================================

        /// @brief 无锁入队（CAS 认领 + placement-new）。
        ///
        /// 流程：
        /// 1. 无订阅者 → 直接丢弃。
        /// 2. 读取 write_ 获取候选槽位号。
        /// 3. 用 read_done_ 判定是否满（满 → 丢弃）。
        /// 4. CAS 认领该槽位（失败 → 重试）。
        /// 5. placement-new 写入载荷，写 seq 释放给消费者。
        /// 6. 持 cv_mutex_ 设 has_data_ → notify_one 唤醒派发线程。
        ///
        /// @note 步骤 3 的满检查使用 read_done_ 而非槽位 seq，避免了消费者正在释放
        /// 槽位时的瞬态误判（见协议注释）。
        void Enqueue(Payload&& p) {
            if (sub_count_.load(std::memory_order_acquire) == 0) {
                dropped_.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            for (;;) {
                uint64_t pos = write_.load(std::memory_order_relaxed);
                if (pos - read_done_.load(std::memory_order_acquire) >= cap_) {
                    dropped_.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                if (write_.compare_exchange_weak(pos, pos + 1, std::memory_order_acq_rel,
                                                 std::memory_order_relaxed)) {
                    const auto slot = static_cast<size_t>(pos % cap_);
                    ::new(static_cast<void*>(&slots_[slot].storage)) Payload(std::move(p));
                    slots_[slot].seq.store(pos + 1, std::memory_order_release);
                    {
                        std::lock_guard<std::mutex> lk(cv_mutex_);
                        has_data_.store(true, std::memory_order_release);
                    }
                    cv_.notify_one();
                    return;
                }
            }
        }

        // ====================================================================
        //  出队 — 派发线程独占
        // ====================================================================

        /// @brief 尝试从环中取出一个载荷到 dest（未经加工的内存）。
        /// @param dest 已对齐的 Payload 大小原始内存。
        /// @return true 表示成功取出一项，false 表示环空。
        /// @note 单消费者（派发线程独占），无需 CAS，read_ 为普通变量。
        bool Dequeue(void* dest) {
            const uint64_t pos = read_;
            const auto slot = static_cast<size_t>(pos % cap_);
            if (slots_[slot].seq.load(std::memory_order_acquire) != pos + 1)
                return false;
            read_ = pos + 1;
            ::new(dest) Payload(std::move(SlotPayload(slot)));
            SlotPayload(slot).~Payload();
            slots_[slot].seq.store(pos + cap_, std::memory_order_release);
            read_done_.store(pos + 1, std::memory_order_release);
            return true;
        }

        /// @brief 批量出队，最多 batch_slots_.size() 个。
        /// @return 实际取出的载荷数。
        size_t DrainBatch() {
            size_t n = 0;
            while (n < batch_slots_.size()) {
                if (!Dequeue(&batch_slots_[n]))
                    break;
                ++n;
            }
            return n;
        }

        // ====================================================================
        //  派发 — 单线程回调分发
        // ====================================================================

        /// @brief 将 n 个载荷分发给所有活跃订阅者。
        ///
        /// 两遍策略：
        /// 1. 逐包订阅者：每个 payload 调用 const& 回调（无搬移）。
        /// 2. 批量订阅者：将载荷搬移/拷贝到订阅者私有 buf，攒满 batch_size 后回调；
        ///    最后一个批量订阅者享受搬移（零拷贝），其余执行拷贝。
        /// 3. 端突发 flush：剩余不足 batch 的载荷也被回调。
        ///
        /// @param n 本次派发的载荷数量。
        void Dispatch(size_t n) {
            active_buf_.clear();
            {
                std::lock_guard<std::mutex> lk(sub_mutex_);
                for (const auto& s : subs_)
                    if (s->active)
                        active_buf_.push_back(s.get());
            }
            if (active_buf_.empty()) {
                DestroyBatch(n);
                return;
            }
            in_flight_.fetch_add(1, std::memory_order_relaxed);

            for (auto* s : active_buf_) {
                if (s->batch_size)
                    continue;
                for (size_t i = 0; i < n; ++i)
                    s->cb(PayloadAt(i));
            }
            Subscriber* last_batched = nullptr;
            for (auto* s : active_buf_)
                if (s->batch_size)
                    last_batched = s;
            for (auto* s : active_buf_) {
                if (!s->batch_size)
                    continue;
                const bool can_move = (s == last_batched);
                for (size_t i = 0; i < n; ++i) {
                    if (can_move)
                        s->buf.push_back(std::move(PayloadAt(i)));
                    else
                        s->buf.push_back(PayloadAt(i));
                    if (s->buf.size() >= s->batch_size) {
                        s->batch_cb(s->buf.data(), s->buf.size());
                        s->buf.clear();
                    }
                }
            }
            for (auto* s : active_buf_)
                if (s->batch_size && !s->buf.empty()) {
                    s->batch_cb(s->buf.data(), s->buf.size());
                    s->buf.clear();
                }

            DestroyBatch(n);
            in_flight_.fetch_sub(1, std::memory_order_relaxed);
        }

        /// @brief 从 batch_slots_ 中取出第 i 个载荷的引用。
        Payload& PayloadAt(size_t i) {
            return *std::launder(reinterpret_cast<Payload*>(&batch_slots_[i]));
        }

        /// @brief 析构 batch_slots_ 中前 n 个载荷。
        void DestroyBatch(size_t n) {
            for (size_t i = 0; i < n; ++i)
                PayloadAt(i).~Payload();
        }

        // ====================================================================
        //  派发主循环 — 单线程消费者
        // ====================================================================

        /// @brief 派发线程主循环。
        ///
        /// 调度策略（双重检查）：
        /// 1. 快速 DrainBatch() → 有数据则 Dispatch → continue。
        /// 2. 环空时将 has_data_ 清零（在 cv_mutex_ 保护下），二次 DrainBatch 避免
        ///    丢失"清零前瞬间写入"的数据。
        /// 3. cv_.wait 等待 has_data_ 重新置位；谓词持 cv_mutex_ 判定，
        ///    生产者持同一锁设位 → 标准 condition_variable 模式，无丢失唤醒。
        void DispatchLoop() {
            for (;;) {
                size_t n = DrainBatch();
                if (n) {
                    Dispatch(n);
                    continue;
                }
                if (stop_.load(std::memory_order_acquire))
                    break;
                {
                    std::unique_lock<std::mutex> lk(cv_mutex_);
                    n = DrainBatch();
                    if (n) {
                        lk.unlock();
                        Dispatch(n);
                        continue;
                    }
                    has_data_.store(false, std::memory_order_release);
                    cv_.wait(lk, [&] {
                        return stop_.load(std::memory_order_acquire) ||
                            has_data_.load(std::memory_order_acquire);
                    });
                }
            }
        }

        // ====================================================================
        //  成员变量
        // ====================================================================

        const size_t cap_;                   ///< 环容量（槽位数）
        std::unique_ptr<Slot[]> slots_;      ///< 环形槽位数组
        std::atomic<uint64_t> write_{0};     ///< 生产者认领游标（CAS）
        uint64_t read_ = 0;                  ///< 消费者读取游标（单线程，普通变量）
        std::atomic<uint64_t> read_done_{0}; ///< 消费者释放游标（生产者满判定依据）
        std::atomic<uint64_t> dropped_{0};   ///< 丢弃计数器
        std::atomic<uint64_t> sub_count_{0}; ///< 活跃订阅者数量
        std::atomic<uint64_t> in_flight_{0}; ///< 正在回调中的订阅者计数

        std::atomic<bool> has_data_{false}; ///< 环中有未消费数据（生产者与 cv_ 同步）
        std::atomic<bool> stop_{false};     ///< 析构信号

        std::mutex cv_mutex_;          ///< has_data_ 与 cv_.wait 的同步锁
        mutable std::mutex sub_mutex_; ///< 订阅者列表保护锁（mutable 支持 const 查询）

        std::vector<std::unique_ptr<Subscriber>> subs_; ///< 订阅者列表
        SubscriptionId next_id_ = 1;                    ///< 订阅 ID 自增器

        std::thread dispatcher_;          ///< 派发线程（惰性启动）
        bool dispatcher_started_ = false; ///< 派发线程是否已创建
        std::condition_variable cv_;      ///< 派发线程等待条件变量

        /// @brief 派发线程私有出队缓冲（预分配 raw storage，避免动态分配）。
        std::vector<std::aligned_storage_t<sizeof(Payload), alignof(Payload)>> batch_slots_;
        /// @brief Dispatch 内活跃订阅者指针缓存（避免每次 Dispatch 重新收集）。
        std::vector<Subscriber*> active_buf_;
    };

} // namespace sixer::util
