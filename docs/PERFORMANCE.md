# Sixer 性能指南（语言层优化）

> 定位：在**语言与编译层**能做的性能优化清单。原则：**先标对热点，再动代码**。
> 与 [FRAMEWORK.md](FRAMEWORK.md) §2（语言选型）、[IMPLEMENTATION.md](IMPLEMENTATION.md)（接口契约）配套。
>
> 一句话结论：本框架大部分是 **I/O-bound**（硬件/OpenOCD 子进程/网络），
> CPU 级优化空间集中在 **trace 数据路径** 与 **大块内存 hex 编解码** 两处，其余保持现状。

---

## 目录

1. [热点诊断（先读这节）](#1-热点诊断先读这节)
2. [优化清单（按热点）](#2-优化清单按热点)
3. [编译层](#3-编译层)
4. [测量与基准约定](#4-测量与基准约定)
5. [明确不优化清单](#5-明确不优化清单)
6. [相关文档](#6-相关文档)

---

## 1. 热点诊断（先读这节）

| 路径 | 瓶颈性质 | CPU 优化价值 |
|---|---|---|
| 烧写 Flash | 硬件擦写 + OpenOCD 子进程 | 无（I/O-bound） |
| 采样 Profiler | halt→读PC→resume 的 RDP 往返 | 几乎无（硬件延迟主导） |
| RPC 请求处理 | 低频（操作级） | 低 |
| **Trace 数据路径** | SWO @2MHz ≈ 200KB+/s 逐字节解析 + 逐包分发 | **高（唯一持续 CPU 热点）** |
| **大块内存读** | RDP `m` 包 hex 编解码 2 倍膨胀 | 中高 |
| DAL 文本解析 | telnet 输出解析 | 中 |

> 80% 的 CPU 时间本就不该花在 C++ 上。优化前先用 [§4 基准](#4-测量与基准约定) 确认热点。

---

## 2. 优化清单（按热点）

### 2.1 Trace 数据路径（最高杠杆）

1. **事件 typed 化，JSON 只在 RPC 边界**（契约已改，见 IMPLEMENTATION.md §3.1）：
   内部 `EventBus` 用 `TopicBus<Payload>` 传类型化值，**禁止在事件路径做 `nlohmann::json` 序列化**；
   只有 `JsonRpcServer::notify` 发往客户端时才序列化。
2. **零拷贝环形缓冲**：trace 读线程预分配大连续缓冲，解析就地、按需拷贝；**绝不逐包 `new`/分配**。
3. **批量投递**：攒 N 包（默认 64）一次回调（`subscribeBatched`），避免逐包 `std::function` 分发。
4. **`span<const uint8_t>` 切片**：解析 header/payload 用 span，不复制。

### 2.2 RDP 内存/寄存器

1. **写内存用 binary `X` 包**替代 hex `M` 包：免 2 倍 hex 膨胀与解码。
2. **`qSupported` 后启用 `QStartNoAckMode`**：去掉每包 `+/-` 确认，**每包省一次往返**——对采样器与分页读内存直接提效。
3. **读侧 hex 解码手写查表**：每字节查表落值，比逐字符分支快一个数量级。
4. **数字解析用 `std::from_chars`**（C++17，无 locale、无异常），解析 `0x…` 地址；**禁用 `stoi`/`stringstream`**。

### 2.3 DAL 文本解析

- `std::string_view` 切分 + `from_chars` 转数字；禁止 `std::stringstream`。
- 目标字符串一次性 `reserve`，避免逐字节 `+=` 触发重分配。

### 2.4 DWARF / 符号表（加载期一次，性价比高）

- **Struct-of-Arrays**：行表存 `(addr[], line[], fileIdx[])` 三个平行数组，替代 `vector<struct>`——二分命中缓存友好、内存减半。
- **字符串池**：文件名/符号名放一块连续存储，符号表只存偏移，消灭海量小分配。
- 二分查找 + 预分配（`reserve`）。

---

## 3. 编译层

| 开关 | 理由 | 注意 |
|---|---|---|
| `-fno-exceptions -fno-rtti` | 框架用 `Result<T>` 不用异常、无 RTTI（FRAMEWORK.md §2.2 正是如此） | 一致且代码更小、优化更激进 |
| `-flto`（LTO） | 跨翻译单元内联 | CI 构建时间增加 |
| trace 解析模块单独 `-O3` | 热点模块激进优化 | 其余保持 `-O2` |
| **禁用 `-ffast-math`** | 嵌入式语义敏感 | — |

---

## 4. 测量与基准约定

- **解析器/EventBus 必须有 benchmark 单测**（`benchmark_*.cpp`，`tests/benchmark/`）：
  hex 解码、RDP 帧解析、ITM 包解析、行表二分、EventBus 批量投递。
- **流程**：profile 确认热点 → 按 §2 优化 → 复测；benchmark 数字进 PR 描述。
- **回归门禁**：相同数据集的 benchmark 不得明显回退（CI 记录基线，±10% 告警）。
- 宿主侧 profile：Windows 用 VS Profiler / `perf`（WSL）；采样器本身用 trace 数据做离线回放验证。

---

## 5. 明确不优化清单

| 项 | 原因 |
|---|---|
| Flash 烧写 | 硬件擦写几十 ms，C++ 优化收益为 0 |
| SamplerProfiler | 瓶颈是 RDP 往返，唯一可做的是 `QStartNoAckMode` + 批量，不做 CPU 微优化 |
| RPC 低频路径 | 一次操作才调几次 |
| GUI 刷新 | 已节流（50ms 合并），无需再动 |

---

## 6. 相关文档

- [FRAMEWORK.md](FRAMEWORK.md) — 语言选型（§2）、贯穿性模式（§5）
- [IMPLEMENTATION.md](IMPLEMENTATION.md) — 事件契约（§3.1、§11.1）、TraceController（§8.1）
- [knowledge/perf-analysis.md](knowledge/perf-analysis.md) — trace 包解码、DWT、采样方法
