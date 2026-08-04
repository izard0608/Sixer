# util — Sixer 基础设施库

本目录包含 Sixer 全项目共用的基础组件：错误处理、日志、事件总线、线程工具。

**面向读者**：用过 STM32CubeMX + Keil 做机器人开发，写 C++17 裸机/RTOS 代码，用过 FreeRTOS
的任务/信号量但没接触过 C++ 标准库的多线程设施，没用过 spdlog / nlohmann / vcpkg。

**目录**

- [速览：每个文件做什么](#速览每个文件做什么)
- [1. 错误处理：Error / Result\<T\> / Status](#1-错误处理error--resultt--status)
- [2. 错误码表：ErrorCodes.h](#2-错误码表errorcodesh)
- [3. 你用过的库：spdlog、nlohmann、vcpkg 简介](#3-你用过的库spdlognlohmannvcpkg-简介)
- [4. 日志：Logger / SIXER_LOGI](#4-日志logger--sixer_logi)
- [5. 从 RTOS 到 C++ 线程](#5-从-rtos-到-c-线程)
- [6. 线程池：ThreadPool](#6-线程池threadpool)
- [7. 串行执行器：Strand](#7-串行执行器strand)
- [8. 事件总线：EventBus](#8-事件总线eventbus)
- [9. JSON 别名：Json.h](#9-json-别名jsonh)

---

## 速览：每个文件做什么

| 文件 | 一句话 | 涉及多线程？ |
|---|---|---|
| `Error.h` | 统一的"操作成功/失败"结果容器，替代 try-catch | 否 |
| `ErrorCodes.h` | 全项目错误码常量表（-1001, -2001...） | 否 |
| `Json.h` | `nlohmann::json` 的别名，方便未来换库 | 否 |
| `Log.h` / `Log.cpp` | 带模块标签的结构化日志，底层用 spdlog | 安全（spdlog 内部包了） |
| `ThreadPool.h` | 固定数量的工作线程，排队执行任务 | 是 |
| `Strand.h` | 保证一组任务按顺序执行，不会同时跑 | 是 |
| `EventBus.h` | 发布-订阅消息通道：A 发消息，B/C/D 收 | 是（无锁） |

---

## 1. 错误处理：Error / Result\<T\> / Status

### 1.1 为什么不直接用异常（try-catch）？

Sixer 全局禁用 C++ 异常（编译选项 `-fno-exceptions`）。在嵌入式/系统编程中：

- 异常会导致代码膨胀和不可预测的控制流跳转——类似 RTOS 里 ISR 中不能做的事
- 跨模块抛异常 + 异步回调（中断/事件）会出大问题
- 每个错误都**显式处理**——像 RTOS 任务检查返回值一样，清晰可控

### 1.2 Error — 错误本身

```cpp
struct Error {
    int code;            // 错误码，负值。如 -1001 表示"OpenOCD 启动失败"
    std::string message; // 人类可读的描述（英文）
    Json data;           // 附带的详细信息。如：{"sector": 12, "expected": "0xAB"}
};
```

`data` 字段是嵌入式场景的特殊需求：烧写校验失败时，不只说"失败了"，还告诉**哪个扇区**、**期望什么值**、**实际读到什么值**。这样上层（AI、CLI、GUI）可以直接拿到结构化诊断信息。

### 1.3 Result\<T\> — 操作的结果容器

`Result<T>` 只有两种状态：**成功**（持有 T 类型值）或**失败**（持有 Error）。

```cpp
// 返回成功
Result<int> r = Result<int>::Ok(42);

// 返回失败：错误码 + 消息
Result<int> r = Result<int>::Fail(kErrTimeout, "connection timed out");

// 使用：先检查，再取值
if (r.IsOk()) {            // 或 if (r) —— 类似 RTOS 里检查 pdPASS
    int value = r.Value(); // 安全取出
} else {
    Error& e = r.GetError();
    printf("错误码: %d, 消息: %s\n", e.code, e.message.c_str());
}
```

**重要规则**：`Value()` 之前必须检查 `IsOk()`。如果 Result 是失败的而你调了 `Value()`——debug 模式断言触发（像 HardFault 立刻暴露），release 模式行为未定义。这是一个"犯错立刻暴露"的设计。

`TakeValue()` vs `Value()`：
- `Value()` — 返回引用，Result 仍然持有该值
- `TakeValue()` — 把值**移动**出来（类似 `std::move`），调用后不要再访问

### 1.4 Status — 无返回值的 Result

```cpp
Status s = doSomething(); // 像 FreeRTOS 的 xTaskCreate 返回 pdPASS/pdFAIL
if (!s) {
    // 失败了，查看 s.GetError()
}
```

`Status` = `Result<std::monostate>`（`std::monostate` = 空占位类型，类似 `void` 但可实例化）。

---

## 2. 错误码表：ErrorCodes.h

按千位数字分段，像 STM32 的 IRQ 编号按外设分类一样：

| 范围 | 所属层 | 举例 |
|---|---|---|
| -32700 ~ -32600 | JSON-RPC 标准 | `kRpcParseError = -32700` |
| -1xxx | 传输 / DAL 层 | `kErrOpenocdStart = -1001` |
| -2xxx | 目标设备 | `kErrTargetNotConnected = -2001` |
| -3xxx | 烧写 | `kErrImageInvalid = -3001` |
| -4xxx | Trace / Profiler | `kErrBufferOverflow = -4002` |
| -5xxx | 服务 / 安全 | `kErrAuthFailed = -5001` |
| -6xxx | 内部 | `kErrNotImplemented = -6002` |

---

## 3. 你用过的库：spdlog、nlohmann、vcpkg 简介

本项目用了几个你可能没接触过的第三方 C++ 库。一句话说明：

| 库 | 是什么 | 类比 |
|---|---|---|
| **spdlog** | C++ 日志库 | 类似 RTOS 里你自己写的 `log_printf()`，但支持按级别过滤（TRACE→ERROR）、自动加时间戳、同时输出到控制台和文件、线程安全 |
| **nlohmann/json** | C++ JSON 解析/生成库 | 类似 Python 的 `json` 模块。`nlohmann::json j; j["key"] = value;` 即可创建 JSON，不用手拼字符串 |
| **vcpkg** | C++ 包管理器 | 类似 STM32CubeMX 的固件包管理器（Firmware Package），但是管理 C++ 库的。`vcpkg.json`（manifest 模式）= 声明"本工程需要 spdlog v1.x、nlohmann v3.x"，`vcpkg install` 自动下载编译 |
| **Capstone** | 反汇编引擎 | 把二进制机器码翻译成汇编指令字符串。支持 ARM/Thumb/Thumb-2/x86/... |
| **asio** | 异步网络库 | TCP/WebSocket/串口通信，事件驱动模型（向一个 `io_context` 注册回调，有数据到了自动调你——类似中断服务例程） |

---

## 4. 日志：Logger / SIXER_LOGI

### 4.1 基本用法

```cpp
// 最常用：格式化日志（spdlog 用 {} 占位，类似 Python f-string，不是 printf 的 %s）
SIXER_LOGI("flash", "writing sector {} of {}", 3, 12);
// 输出: [1785832256] [info] [sixer] flash: writing sector 3 of 12

SIXER_LOGW("dal", "retry {} / {}", attempt, maxRetries);
SIXER_LOGE("trace", "buffer overflow! dropped {}", lostCount);
```

五级日志，和 RTOS 里你习惯的"调试开关"类似但更精细：

| 宏 | 级别 | 什么时候用 |
|---|---|---|
| `SIXER_LOGT(scope, ...)` | Trace | 恨不得每一步都打出来（默认关闭） |
| `SIXER_LOGD(scope, ...)` | Debug | 开发调试信息 |
| `SIXER_LOGI(scope, ...)` | Info | 正常事件：启动/停止/连接/烧写完成 |
| `SIXER_LOGW(scope, ...)` | Warn | 告警：重试/降级/接近上限——程序还能跑但值得关注 |
| `SIXER_LOGE(scope, ...)` | Error | 错误：操作失败但程序不崩溃 |

### 4.2 scope 参数

`scope` 是一个固定字符串，标记日志来自哪个模块：`dal`、`debug`、`flash`、`trace`、`profiler`、`server`、`mcp`、`project`。类似 RTOS 里你给不同任务打标签。

### 4.3 为什么 SIXER_LOGD 在热路径也无开销

`Logf` 模板在调用 spdlog 做字符串格式化**之前**先读一个原子变量检查级别——级别不够就直接返回，字符串不格式化。类似 RTOS 里 `#if DEBUG_ENABLED` 的编译期开关，但这是运行时可调、且零开销。

### 4.4 测试用：SetSink

单元测试不想往控制台刷日志时可以注入自定义回调：

```cpp
Logger::Instance().SetSink([](const Entry& e) {
    // 测试代码把日志存到 vector 里，跑完断言内容
});
```

---

## 5. 从 RTOS 到 C++ 线程

如果你用过 FreeRTOS，多线程的核心概念你应该已经熟悉了。下面是从 RTOS 到 C++ std::thread 的对照表：

| FreeRTOS 概念 | C++ 等价 | 关键区别 |
|---|---|---|
| `xTaskCreate(task, ...)` | `std::thread t(task)` | C++ 线程创建即运行，没有"先创建再启动"的两步 |
| `xSemaphoreCreateMutex()` | `std::mutex m` | 用法几乎一样：`lock → 访问 → unlock` |
| `taskENTER_CRITICAL()` | `std::lock_guard lock(m)` | **RAII 锁**——构造时自动 lock，离开 `{}` 作用域自动 unlock。不用担心忘记解锁 |
| `xTaskNotifyWait()` / `ulTaskNotifyTake()` | `std::condition_variable cv` | `cv.wait(lock, predicate)` 阻塞等条件满足；`cv.notify_one()` 唤醒一个等待者 |
| `xSemaphoreGiveFromISR()` | 无直接等价（C++ 线程不是 ISR） | C++ 标准的并发设施假设你在线程上下文，不区分 ISR vs 任务 |

### 5.1 数据竞争（data race）

和 RTOS 里两个任务同时写一个全局变量一样，C++ 多线程也有这个问题：

```cpp
int counter = 0; // 全局变量，两个线程同时 ++ 可能丢计数

// 解决：用 std::mutex（和 RTOS mutex 一样）
std::mutex mtx;
{ 
    std::lock_guard lock(mtx); // 构造 = lock，离开作用域 = unlock
    counter++; 
}
```

### 5.2 RAII 锁为什么重要

FreeRTOS 里：`taskENTER_CRITICAL(); do_work(); taskEXIT_CRITICAL();`
问题：如果 `do_work()` 中途 return 或提前退出，你忘了 `taskEXIT_CRITICAL()` → 死锁。

C++ 的 `std::lock_guard` 解决了这个问题：锁的 unlock 在析构函数里，无论从哪条路径离开 `{}` 块，析构函数必定执行 → 锁必定释放。这就是 RAII 在多线程里最实用的体现。

### 5.3 condition_variable — 任务通知的 C++ 版

```cpp
std::mutex mtx;
std::condition_variable cv;
bool data_ready = false;

// 等待方（≈ xTaskNotifyWait）          // 通知方（≈ xTaskNotify）
std::unique_lock lock(mtx);            { std::lock_guard lock(mtx);
cv.wait(lock, [&]{                       data_ready = true;
    return data_ready;                  }
});                                      cv.notify_one();
// data_ready 必为 true
```

`cv.wait(lock, predicate)` 做三件事：1) 原子地 unlock + 进入睡眠 2) 被 notify 唤醒 3) 重新 lock。这个"原子性"在 RTOS 里是由内核保证的，C++ 标准库也保证。

---

## 6. 线程池：ThreadPool

### 6.1 为什么需要线程池

和裸机/RTOS 不同，桌面程序频繁创建/销毁 `std::thread` 有内核开销（类似 FreeRTOS 里你不想动态创建/删除任务，而是一开始创建好）。线程池**预创建**固定数量线程，任务来了丢进队列——线程取任务执行但不退出。

### 6.2 用法

```cpp
#include "core/util/ThreadPool.h"
using sixer::util::ThreadPool;

ThreadPool pool(4); // 4 个工作线程。传 0 则自动取 CPU 核心数

// 提交任务——线程安全，可从任意线程调用
pool.Submit([] { doHeavyComputation(); });
pool.Submit([] { processData(); });

// pool 析构时：等所有已提交任务跑完，线程退出（类似 vTaskDelete 前等任务完成）
```

### 6.3 内部如何工作

```
Submit(task)
     │
     ▼
┌─────────────┐      ┌──────────────┐
│  任务队列    │◄────│ 工作线程 #1   │ 循环取任务执行
│ [t3][t2][t1]│◄────│ 工作线程 #2   │
│  (FIFO)     │◄────│ 工作线程 #3   │
└─────────────┘ 取走 └──────────────┘
```

- 加任务：`lock → push_back → notify_one`（唤醒一个线程）
- 取任务：`cv.wait（等通知）→ pop_front → unlock → 执行`。**执行期间不持锁**，其他线程可以同时入队/出队。
- 停止：`stop_ && queue_.empty()` → 所有线程退出

当前是单一全局队列 + 全局锁（`ponytail:` 标记）。如果日后吞吐量不足，升级为无锁 work-stealing 池——类似 RTOS 里多队列调度替代单队列。

### 6.4 注意事项

- 提交的任务**不能抛异常**（`-fno-exceptions` 下抛了 = 直接 `std::terminate`，程序挂）
- 任务别 sleep 太久——会占住工作线程（类似 RTOS 里低优先级任务阻塞高优先级需要的资源）
- 析构时**会等所有已提交任务跑完**才退出，不是强杀

---

## 7. 串行执行器：Strand

### 7.1 问题场景

假设你有一个 `DeviceController` 对象，它有 `sendCommand()` 和 `readResponse()` 两个方法，都是操作同一个 socket（就像两个 FreeRTOS 任务操作同一个 UART）。如果线程 A 调 `sendCommand()` 的同时线程 B 调 `readResponse()`，socket 状态就乱了。

你需要的是保证"这两个操作不会同时执行"——一个做完下一个才能开始。这就是 Strand。

### 7.2 用法

```cpp
ThreadPool pool(4);
Strand deviceStrand(pool); // 串行执行器，绑定线程池

// 三个任务保证按序执行——永远不并发
deviceStrand.Post([] { sendCommand("halt"); });
deviceStrand.Post([] { readResponse();       });
deviceStrand.Post([] { sendCommand("run");   });

// Wrap：把函数"串行化包装"
auto safeHandler = deviceStrand.Wrap([] {
    handleEvent(); // 无论谁调 safeHandler，handleEvent 都在 Strand 上串行执行
});
```

### 7.3 执行期间不持锁

Drain 循环的关键设计：加锁取任务 → **解锁** → 执行任务 → 加锁取下一个。这和 RTOS 里"拿消息→出临界区→处理消息"的模式一样——执行期间其他线程可以向队列添加任务，不需要等当前任务完成。

---

## 8. 事件总线：EventBus

### 8.1 概念

`EventBus` 是**发布-订阅（Pub-Sub）**模式。类似 RTOS 里的消息队列，但：
- 一个发布者发消息，**多个**订阅者同时收到（RTOS 队列是一对一）
- 发布者和订阅者完全解耦——谁在听、有多少人听，发布者不知道也不关心

```
发布者                    事件总线                  订阅者
Publish(event) ──► ┌──────────────┐ ──► 订阅者 A 的 callback
                   │   环形缓冲    │ ──► 订阅者 B 的 callback  
                   └──────────────┘ ──► 订阅者 C 的 callback
```

Sixer 中的典型场景：`DeviceController` 发布 `TargetEvent`（目标暂停/断点/探针丢失），`DebugSession` 和 GUI 各自订阅——但它们之间没有直接依赖。

### 8.2 两种订阅方式

```cpp
#include "core/util/EventBus.h"
using sixer::util::EventBus;

struct TracePacket { uint64_t ts; uint8_t port; std::vector<uint8_t> payload; };
EventBus<TracePacket> bus(4096); // 环形容量 4096

// 方式 1：逐包订阅（普通频率）
auto id1 = bus.Subscribe([](const TracePacket& p) {
    printf("port %d @ %llu\n", p.port, p.ts);
});

// 方式 2：批量订阅（高频路径推荐——trace 每秒几万包时用这个）
auto id2 = bus.SubscribeBatched([](const TracePacket* batch, size_t count) {
    for (size_t i = 0; i < count; ++i) process(batch[i]);
}, 64); // 攒够 64 个回调一次

// 发布（拷贝版/移动版）
bus.Publish(TracePacket{...});
bus.Publish(std::move(packet)); // 避免拷贝

// 退订
bus.Unsubscribe(id1); // 返回后保证该回调不再被调用
```

### 8.3 环形缓冲与无锁入队

内部是一个**无锁环形缓冲**（Vyukov 算法变体），不使用 `std::mutex`：

```
 ┌───┬───┬───┬───┬───┬───┬───┬───┐
 │ 0 │ 1 │ 2 │ 3 │ 4 │ 5 │ 6 │ 7 │  槽位（默认 4096 个）
 └───┴───┴───┴───┴───┴───┴───┴───┘
   ▲                       ▲
   read（消费者）          write（生产者，原子 CAS 认领）
```

- 生产者用原子 CAS（Compare-And-Swap，不可打断的"读-改-写"指令）认领槽位
- 消费者是单独一条派发线程，从 `read` 位置取事件，分发给订阅者
- 环满了？**直接丢弃并递增 `Dropped()` 计数器**——像 RTOS 队列满时的行为，绝不阻塞调用方

### 8.4 关键行为约定

- `Publish` 永不阻塞——适合从中断/时间关键路径调用
- `Unsubscribe` 返回后，回调保证不再被调用
- 无订阅者时 `Publish` 直接丢弃
- 批量订阅端突发处理：哪怕队列只剩 3 个事件（不足 batch=64），也会在派发末尾 flush 掉

---

## 9. JSON 别名：Json.h

```cpp
namespace sixer {
    using Json = nlohmann::json; // nlohmann::json → 统一别名
}
```

全项目用 `sixer::Json` 而非裸 `nlohmann::json`。唯一目的：未来要换 JSON 库（如出于性能或许可原因）时只改这一行。**热路径禁止 JSON 序列化**——序列化只在 RPC 和日志边界发生。
