# util — Sixer 基础设施库

本目录包含 Sixer 全项目共用的基础组件：错误处理、日志、事件总线、线程工具。
如果你是 C++ 新手或对多线程不熟悉，本文档从零开始解释每个组件。

**目录**

- [速览：每个文件做什么](#速览每个文件做什么)
- [1. 错误处理：Error / Result\<T\> / Status](#1-错误处理error--resultt--status)
- [2. 错误码表：ErrorCodes.h](#2-错误码表errorcodesh)
- [3. 日志：Logger / SIXER_LOGI](#3-日志logger--sixer_logi)
- [4. 什么是"线程"（如果你不熟悉）](#4-什么是线程如果你不熟悉)
- [5. 线程池：ThreadPool](#5-线程池threadpool)
- [6. 串行执行器：Strand](#6-串行执行器strand)
- [7. 事件总线：EventBus](#7-事件总线eventbus)
- [8. JSON 别名：Json.h](#8-json-别名jsonh)

---

## 速览：每个文件做什么

| 文件 | 一句话 | 多线程？ |
|---|---|---|
| `Error.h` | 统一的"操作成功/失败"结果容器 | 否 |
| `ErrorCodes.h` | 全项目错误码常量表（-1001, -2001...） | 否 |
| `Json.h` | `nlohmann::json` 的别名，方便未来换库 | 否 |
| `Log.h` / `Log.cpp` | 带模块标签的结构化日志，底层用 spdlog | 安全（spdlog 包了） |
| `ThreadPool.h` | 固定数量的工作线程，排队执行任务 | 是 |
| `Strand.h` | 保证一组任务按顺序执行，不会同时跑 | 是 |
| `EventBus.h` | 发布-订阅消息通道：A 发消息，B/C/D 收 | 是（无锁） |

---

## 1. 错误处理：Error / Result\<T\> / Status

### 1.1 为什么不直接用异常（try-catch）？

Sixer 全局禁用 C++ 异常（编译选项 `-fno-exceptions`）。原因是：

- 嵌入式/系统编程里，异常会导致不可预测的代码膨胀和控制流跳转
- 跨模块抛异常 + 异步回调会出大问题
- 每个错误都**显式处理**，代码读起来更清晰——没有"这段代码可能从哪里飞出去"的焦虑

### 1.2 Error — 错误本身

```cpp
struct Error {
    int code;          // 错误码，负值。如 -1001 表示"OpenOCD 启动失败"
    std::string message; // 人类可读的描述（英文）
    Json data;          // 附带的详细信息。如：{"sector": 12, "expected": "0xAB"}
};
```

`data` 字段是一个嵌入式开发的特殊需求：烧写校验失败时，不只告诉用户"失败了"，还告诉 AI 或上层逻辑**哪个扇区**、**期望什么值**、**实际读到什么值**。这样 Claude Code 等 AI 客户端可以直接诊断问题。

### 1.3 Result\<T\> — 操作的结果容器

`Result<T>` 只有两种状态：**成功**（持有 T 类型的值）或**失败**（持有 Error）。

```cpp
// --- 返回成功 ---
Result<int> r = Result<int>::Ok(42);

// --- 返回失败 ---
Result<int> r = Result<int>::Fail(kErrTimeout, "connection timed out");

// --- 使用 ---
if (r.IsOk()) {            // 或 if (r)
    int value = r.Value(); // 取出成功值
} else {
    Error& e = r.GetError();
    printf("错误码: %d, 消息: %s\n", e.code, e.message.c_str());
}
```

**重要规则**：调用 `Value()` 之前**必须先**检查 `IsOk()`。如果 Result 是失败的而你调了 `Value()`，debug 模式下会触发断言崩溃（告诉你写错了），release 模式下行为未定义。这是一个"犯错立刻暴露"的设计。

`TakeValue()` 和 `Value()` 的区别：
- `Value()` — 返回引用，Result 仍然持有该值，可以继续读
- `TakeValue()` — 把值**移动**出来，调用后 Result 处于未定义状态（类似"取走"）

### 1.4 Status — 无返回值的 Result

有些操作只需要报告"成功"或"失败"，不需要返回数据（比如 `connect()`、`disconnect()`）。这时候用 `Status`：

```cpp
Status s = doSomething();
if (!s) {
    // 失败，查看 s.GetError()
}
```

`Status` 就是 `Result<std::monostate>` 的别名。`std::monostate` 等价于"空"。

---

## 2. 错误码表：ErrorCodes.h

按千位数字分段，一眼看出错误来自哪个层：

| 范围 | 所属层 | 举例 |
|---|---|---|
| -32700 ~ -32600 | JSON-RPC 标准 | `kRpcParseError = -32700` |
| -1xxx | 传输 / DAL | `kErrOpenocdStart = -1001` |
| -2xxx | 目标设备 | `kErrTargetNotConnected = -2001` |
| -3xxx | 烧写 | `kErrImageInvalid = -3001` |
| -4xxx | Trace / Profiler | `kErrBufferOverflow = -4002` |
| -5xxx | 服务 / 安全 | `kErrAuthFailed = -5001` |
| -6xxx | 内部 | `kErrNotImplemented = -6002` |

---

## 3. 日志：Logger / SIXER_LOGI

### 3.1 基本用法

```cpp
// 最常用：格式化日志（用 {} 做占位符，类似 Python 的 f-string）
SIXER_LOGI("flash", "writing sector {} of {}", 3, 12);
// 输出: [1785832256] [info] [sixer] flash: writing sector 3 of 12

SIXER_LOGW("dal", "retry {} / {}", attempt, maxRetries);
SIXER_LOGE("trace", "buffer overflow! dropped {}", lostCount);
```

五级日志宏：

| 宏 | 级别 | 用途 |
|---|---|---|
| `SIXER_LOGT(scope, ...)` | Trace | 最详细的调试信息（默认不输出） |
| `SIXER_LOGD(scope, ...)` | Debug | 开发调试信息 |
| `SIXER_LOGI(scope, ...)` | Info | 正常运行时的重要事件（启动/停止/连接） |
| `SIXER_LOGW(scope, ...)` | Warn | 警告（重试/降级/接近上限） |
| `SIXER_LOGE(scope, ...)` | Error | 错误（操作失败但程序继续运行） |

### 3.2 scope 参数

`scope` 是一个固定字符串，标记日志来自哪个模块。合法值：`dal`、`debug`、`flash`、`trace`、`profiler`、`server`、`mcp`、`project`。

### 3.3 为什么 Logf 在格式化前判定级别

`SIXER_LOGD` 在 debug 构建外默认不输出。但如果不加特殊处理，格式化字符串（`fmt::format`）本身有开销。`Logf` 的模板在调用 `fmt::format` **之前**先读一个原子变量检查级别——如果级别不够，整条日志零开销返回。这意味着你可以在热路径（每秒调用几万次的循环）里放心写 `SIXER_LOGD`，不影响性能。

### 3.4 测试用：SetSink

单元测试不想往控制台刷日志时，注入自定义回调：

```cpp
Logger::Instance().SetSink([](const Entry& e) {
    // 把日志存到 vector<string> 里，测试完断言内容
});
```

---

## 4. 什么是"线程"（如果你不熟悉）

在继续阅读 ThreadPool / Strand / EventBus 之前，先花 3 分钟理解线程。

### 4.1 现实类比

想象一个餐厅：

- **单线程**：一个服务员。点菜 → 上菜 → 结账，一件事做完才做下一件。简单，但客人多了就慢。
- **多线程**：多个服务员。1 号服务员给 A 桌点菜的同时，2 号给 B 桌结账。快，但需要协调——两个服务员不能同时修改同一张账单。

### 4.2 核心概念

```cpp
#include <thread>

void cook() { /* 做菜 */ }

std::thread t1(cook);  // 启动一个新线程执行 cook()
// 此时主线程和 t1 线程在**同时运行**

t1.join();  // 等待 t1 结束（主线程在此阻塞）
```

### 4.3 数据竞争（data race）—— 多线程的头号问题

```cpp
int counter = 0;

// 线程 A                    线程 B
counter = counter + 1;      counter = counter + 1;
```

如果 A 和 B 同时执行，结果可能是 1 而不是 2。因为 `counter = counter + 1` 实际分三步：读 → 加 → 写。两个线程的步骤可能交错。

**解决方案**：用 `std::mutex`（互斥锁）保护共享数据。

```cpp
std::mutex mtx;
int counter = 0;

// 线程 A                              线程 B
{ std::lock_guard lock(mtx);           { std::lock_guard lock(mtx);
  counter = counter + 1;                 counter = counter + 1;
}                                      }
```

`std::lock_guard` 在构造时自动加锁、在离开 `{}` 作用域时自动解锁（RAII）。同一时刻只有一个线程能进入被保护的区域，其他线程在外等待。

### 4.4 condition_variable（条件变量）—— "等到某事发生再干活"

```cpp
std::mutex mtx;
std::condition_variable cv;
bool data_ready = false;

// 等待线程                             // 通知线程
std::unique_lock lock(mtx);             { std::lock_guard lock(mtx);
cv.wait(lock, [&]{                        data_ready = true;
    return data_ready;                  }
});                                      cv.notify_one();
// 此处 data_ready 一定为 true
```

`cv.wait(lock, predicate)` 阻塞当前线程，直到谓词返回 `true`。这避免了不停轮询 CPU 的"忙等"。

---

## 5. 线程池：ThreadPool

### 5.1 为什么需要线程池

每次创建/销毁 `std::thread` 有几百微秒的内核开销。如果你的程序需要频繁做小任务，创建线程反而比做任务还慢。线程池**预创建**一批线程，任务来了丢进队列，线程取走执行，线程本身不销毁。

### 5.2 用法

```cpp
#include "core/util/ThreadPool.h"
using sixer::util::ThreadPool;

ThreadPool pool(4);  // 4 个工作线程。传 0 则自动取 CPU 核心数

// 提交任务（线程安全，可从任意线程调用）
pool.Submit([] {
    printf("我在某个工作线程上执行\n");
});

pool.Submit([] {
    doHeavyComputation();
});

// pool 析构时：等所有已提交任务跑完，线程退出
```

### 5.3 内部如何工作

```
 Submit(task)
     │
     ▼
┌─────────────┐      ┌──────────────┐
│  任务队列    │◄────│ 工作线程 #1   │  不断从队列取任务执行
│ [t3][t2][t1]│◄────│ 工作线程 #2   │
│  (FIFO)     │◄────│ 工作线程 #3   │
└─────────────┘ 取走 └──────────────┘
```

- 队列是 `std::deque<std::function<void()>>`（双端队列）
- 加任务时：`lock → push_back → notify_one`（唤醒一个线程）
- 取任务时：`wait（等通知）→ pop_front → unlock → 执行`
- 停止时：所有线程在 `stop_ && queue_.empty()` 条件满足后退出

### 5.4 注意事项

- 提交的任务**不能抛异常**（`-fno-exceptions` 下抛了就是 `std::terminate`，程序直接挂）
- 任务里不要做`std::this_thread::sleep_for(10秒)`——会占住一个工作线程，其他排队的任务等着
- 当前是单一全局队列 + 全局锁（`ponytail:` 标记）。如果日后吞吐量是瓶颈，会升级为无锁 work-stealing 池

---

## 6. 串行执行器：Strand

### 6.1 问题场景

假设你有一个设备连接对象，它有两个方法 `sendCommand()` 和 `readResponse()`。这两个方法操作同一个 socket。如果线程 A 调 `sendCommand()` 的同时线程 B 调 `readResponse()`，socket 状态就乱了。

你需要的不是"更多线程"，而是**保证这两个操作不会同时执行**——一个操作做完，下一个才能开始。

这就是 Strand 做的事：**串行化**。

### 6.2 用法

```cpp
ThreadPool pool(4);
Strand deviceStrand(pool);  // 创建一个串行执行器，绑定线程池

// 三个任务保证按序执行，不会并发
deviceStrand.Post([] { sendCommand("halt"); });
deviceStrand.Post([] { readResponse();       });
deviceStrand.Post([] { sendCommand("run");   });

// Wrap：把一个函数"串行化包装"，得到的包装函数可以传给任何异步接口
auto safeHandler = deviceStrand.Wrap([] {
    handleEvent();  // 无论谁在什么线程调用 safeHandler，handleEvent 都在 Strand 上串行执行
});
```

### 6.3 内部如何工作

```
Post(task3)
Post(task2)
Post(task1)  ← 第一个任务触发 Drain 提交到 ThreadPool
     │
     ▼
┌──────────────┐      ┌──────────────┐
│  任务队列     │      │              │
│ [t3][t2][t1] │─────►│ 工作线程     │  循环取任务 → 解锁 → 执行 → 加锁取下一个
│  (FIFO)      │      │              │  执行期间不持锁！
└──────────────┘      └──────┬───────┘
                             │
                             ▼
                      ┌──────────────┐
                      │ 线程池线程   │
                      │ 执行 t1,     │
                      │ 然后 t2,     │
                      │ 然后 t3      │
                      └──────────────┘
```

关键设计：
- **执行期间不持锁**：Drain 在加锁取任务后立刻解锁，然后执行。这样新 Post 可以无等待地往队列加任务。
- **队列空时设 `running_ = false`**：下一个 Post 看到 `running_ == false`，会重新提交 Drain 到线程池。
- 同一 Strand 上的所有任务**总是在同一个线程池上执行**，但不保证是**同一个**线程（池里的任意空闲线程都可以执行下一个任务）。

---

## 7. 事件总线：EventBus

### 7.1 概念

`EventBus` 是**发布-订阅（Pub-Sub）**模式的实现。

```
发布者（Producer）          事件总线            订阅者（Consumer）
                                                    ┌──────────┐
    Publish(event)  ─────►  ┌──────────┐  ────────►│ 订阅者 A  │
                            │ 环形缓冲  │  ────────►│ 订阅者 B  │
                            └──────────┘  ────────►│ 订阅者 C  │
                                                    └──────────┘
```

- 发布者只管把事件往总线里丢，不知道谁在听
- 订阅者注册回调后，每次事件都会被调用
- 发布者和订阅者完全解耦——可以动态加减订阅者

Sixer 中的典型场景：`DeviceController` 发布 `TargetEvent`（目标暂停/断点命中/探针丢失），`DebugSession` 和 GUI 各自订阅。

### 7.2 两种订阅方式

```cpp
#include "core/util/EventBus.h"
using sixer::util::EventBus;

struct TracePacket { uint64_t ts; uint8_t port; std::vector<uint8_t> payload; };

EventBus<TracePacket> bus(4096); // 环形缓冲容量 4096

// --- 方式 1：逐包订阅（普通频率） ---
auto id1 = bus.Subscribe([](const TracePacket& p) {
    printf("port %d @ %llu\n", p.port, p.ts);
});

// --- 方式 2：批量订阅（高频路径推荐） ---
auto id2 = bus.SubscribeBatched([](const TracePacket* batch, size_t count) {
    for (size_t i = 0; i < count; ++i)
        process(batch[i]);
}, 64);  // 攒够 64 个或端突发 flush 时回调一次

// --- 发布（拷贝或移动） ---
bus.Publish(TracePacket{...});
bus.Publish(std::move(packet)); // 避免拷贝

// --- 取消订阅 ---
bus.Unsubscribe(id1);
```

### 7.3 为什么高频路径要用批量订阅

逐包订阅 = 每发布一个事件 → 调用一次回调函数。如果事件频率是每秒 10 万个，回调开销（函数调用 + 虚拟表查找等）会吃掉大量 CPU。

批量订阅 = 攒 64 个事件 → 调用一次回调，传一个数组指针。64 次函数调用变成 1 次，在 trace 场景下这是性能关键。

### 7.4 环形缓冲（无锁队列的简易理解）

`EventBus` 内部不是普通的 `deque`，而是一个**无锁环形缓冲**（lock-free ring buffer）。

```
 ┌───┬───┬───┬───┬───┬───┬───┬───┐
 │ 0 │ 1 │ 2 │ 3 │ 4 │ 5 │ 6 │ 7 │  槽位（Slot），预分配 4096 个
 └───┴───┴───┴───┴───┴───┴───┴───┘
   ▲                       ▲
   │                       │
  read（消费者）          write（生产者）
```

- 发布者用原子 CAS（Compare-And-Swap）认领一个槽位，写入事件
- 消费者（单独的派发线程）从 `read` 位置取走事件，发给所有订阅者
- 如果环满了（生产者追上了消费者），**直接丢弃并递增 `Dropped()` 计数器**——绝不阻塞发布线程

这是 Vyukov 经典单生产者多消费者算法的变体。关键是：**Publish 永不阻塞**。在高频 trace 场景下，宁可丢数据也不能让发布线程卡住，否则影响 OpenOCD 通信。

### 7.5 关键行为约定

- `Publish` 环满时丢弃并递增 `Dropped()`——**不阻塞**调用线程
- `Unsubscribe` 返回后，该订阅者的回调**保证不再被调用**
- 析构时：设置 `stop_` → 唤醒派发线程 → join → 回收环中未消费的事件
- 无订阅者时：`Publish` 直接丢弃（不浪费 CPU 放环里）
- 批量订阅的端突发处理：即使队列里只有 3 个事件（不足 batch=64），也会在本次派发末尾 flush

---

## 8. JSON 别名：Json.h

```cpp
namespace sixer {
    using Json = nlohmann::json;
}
```

全项目使用 `sixer::Json` 而非裸 `nlohmann::json`。唯一的目的是方便未来切换 JSON 库——只改这一行，不用全局替换。热路径禁止 JSON 序列化（序列化只在 RPC 和日志边界发生）。
