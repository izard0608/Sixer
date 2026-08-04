# Sixer 框架详解 —— 语言特性与设计模式视角

> 四份文档的分工：
> - [DEVELOPMENT.md](DEVELOPMENT.md)：**为什么**这么设计（第一性原理、约束、路线图）
> - [IMPLEMENTATION.md](IMPLEMENTATION.md)：**实现什么**（接口契约、实现顺序）
> - [FRAMEWORK.md](FRAMEWORK.md)（本文档）：**代码在 C++ 层面怎么组织**（语言特性、设计模式）
> - [knowledge/](knowledge/)：**领域知识**（OpenOCD、RDP、Cortex-M 等）

---

## 目录

1. [一句话框架描述](#1-一句话框架描述)
2. [C++20 语言特性选型](#2-c20-语言特性选型)
3. [分层 + 端口-适配器（Hexagonal）](#3-分层--端口-适配器hexagonal)
4. [设计模式目录](#4-设计模式目录)
5. [贯穿性模式（Cross-cutting）](#5-贯穿性模式cross-cutting)
6. [反模式与刻意简化（ponytail 纪律）](#6-反模式与刻意简化ponytail-纪律)
7. [语言/模式 ↔ 模块速查表](#7-语言模式--模块速查表)
8. [扩展点一览](#8-扩展点一览)
9. [相关文档](#9-相关文档)

---

## 1. 一句话框架描述

> **分层 + 端口-适配器（Hexagonal）+ 事件驱动 + JSON-RPC 服务边界的 C++20 单仓库项目。**

- **分层**：DAL → 核心模块 → 服务层 → 客户端，每层单向依赖。
- **端口-适配器**：核心模块只依赖抽象端口，OpenOCD 是适配器之一。
- **事件驱动**：模块间异步通信走 EventBus，不回调阻塞。
- **服务边界**：一切能力以 JSON-RPC 暴露，GUI/AI/CLI 平等消费。

---

## 2. C++20 语言特性选型

### 2.1 采用清单

| 特性 | 标准 | 用在哪 | 为什么 |
|---|---|---|---|
| RAII + `std::unique_ptr` | C++11 | 全部资源 | `OpenOCDProcessGuard` 管进程、`FlashController` 持 `IProgrammer`、锁、socket、trace 缓冲；**资源都有拥有者** |
| `std::string_view` | C++17 | 寄存器名、命令参数、RPC 方法名 | 零拷贝传字符串，避免裸指针 |
| `std::optional` | C++17 | `RegBank::get(name)` | 表达"寄存器不存在"而非抛异常 |
| `std::function` / lambda | C++11 | EventBus 回调、`EventSink`、进度回调、RPC handler、鉴权钩子 | 观察者与策略的载体 |
| `std::vector<uint8_t>` | C++11 | 内存/镜像/trace payload | 统一二进制数据载体 |
| `std::chrono` | C++11 | 超时、采样周期、trace 时标 | 强类型时间，杜绝单位混乱 |
| `std::thread`/`mutex`/`condition_variable` | C++11 | DAL 线程、trace 线程、sampler 线程、独占锁、EventBus 队列 | 显式线程模型（见 §5.3） |
| `nlohmann::json` | 库 | 数据模型（RPC、事件、配置、工程） | 语言无关契约的唯一载体 |
| structured binding / `auto` | C++17 | 返回值解构 | 可读性 |
| `constexpr`/`constinit` | C++11/20 | 错误码常量表 | 编译期校验 |
| namespaces | — | `sixer::dal` / `sixer::flash` / … | 模块边界即命名空间边界 |

### 2.2 刻意不用的特性

| 特性 | 不用的理由 |
|---|---|
| **协程**（C++20） | 线程模型保持显式可控（"谁在哪个线程跑"一目了然），避免协程的栈/调度心智负担。项目价值在硬件集成，不在异步优雅度 |
| **异常作为控制流** | 跨进程（RPC）与跨线程（EventBus 回调）都无法抛异常；`Result<T>` 显式、可序列化、可测试（§5.1） |
| **RTTI / dynamic_cast** | 无深多态层级，接口都是浅层（深度 ≤ 2）；用显式类型 + 枚举判断 |
| **`std::expected`**（C++23） | 触发条件未到；自研 `Result<T>` 已够（DEVELOPMENT.md §11.1） |
| **手写 new/delete** | RAII + 智能指针全覆盖 |
| **模板元编程** | 除泛型容器外不需要；克制模板降低编译负担与团队门槛 |
| **虚继承 / 深继承树** | 接口薄、无菱形问题 |

### 2.3 诚实的判断：这是"保守的 C++20"

真正撑起框架的是 **C++11/17 稳定时代的惯例**（RAII、值语义、`std::function`、`Result` 单子、接口注入），C++20 提供的是**工具链自由度**（基线统一、编译器任选）与少量便利。这符合 2.1 的选型逻辑——嵌入式工具追求长期维护与团队可读性，**保守是刻意的，不是能力不足**。

---

## 3. 分层 + 端口-适配器（Hexagonal）

### 3.1 分层图

```
┌─────────────── 客户端层（GUI / CLI / AI-MCP）───────────────┐
└──────────────────────┬─────────────────────────────────────┘
                 JSON-RPC（语言无关，服务边界）
┌──────────────────────┴─────────────────────────────────────┐
│  服务层   JsonRpcServer · ApiRouter（组合根）· McpAdapter    │
├─────────────────────────────────────────────────────────────┤
│  核心模块  FlashController · DebugSession · TraceController  │
│           · SamplerProfiler        （"领域"，不感知 OpenOCD）│
├─────────────────────────────────────────────────────────────┤
│  DAL      DeviceController（门面）                          │
│           端口：IDebuggerBackend · IProcessManager          │
└──────────────────────┬─────────────────────────────────────┘
                 （端口，被适配器实现）
┌──────────────────────┴─────────────────────────────────────┐
│  适配器  OpenOCDAdapter · OpenOCDProcessGuard · MockBackend │
│          OpenOCDProgrammer · SwoItmSource                   │
└─────────────────────────────────────────────────────────────┘
```

### 3.2 端口 vs 适配器

| 端口（抽象） | 适配器（实现） | 未来的适配器 |
|---|---|---|
| `IDebuggerBackend` | `OpenOCDAdapter` | `JLinkBackend` |
| `IProgrammer` | `OpenOCDProgrammer` | `DfuProgrammer`（bootloader） |
| `ITraceSource` | `SwoItmSource` | `EtmSource` / RISC-V trace |
| `IProcessManager` | `OpenOCDProcessGuard` | WSL / 远程 |
| — | `MockOpenOCD` / `MockBackend` | **测试适配器**：证明模式价值——同一套用例跑真适配器与 Mock 两遍 |

### 3.3 数据流示例：一次 `flash.program` 的完整路径

**请求路径**（下行）：
```
JsonRpcServer(TCP/WS)
  → ApiRouter 路由 "flash.program"
  → FlashController::program
  → IProgrammer::program          （策略端口）
  → OpenOCDProgrammer
  → DeviceController::executeCommand   （门面）
  → IDebuggerBackend::executeCommand   （端口）
  → OpenOCDAdapter（telnet 通道）
  → OpenOCD
```

**事件回程**（上行）：
```
OpenOCD 输出 → OpenOCDAdapter → DeviceController（解析为结构化 CmdResult）
  → FlashController → EventBus.publish("flash.progress")
  → JsonRpcServer::notify → 客户端
```

这条路径展示了四层与两个端口各自职责，以及"下行是同步调用、上行是事件推送"的**命令/事件分离**。

---

## 4. 设计模式目录

### 4.1 端口与适配器（Ports & Adapters）⭐ 框架主模式
- **位置**：DAL 端口、Flash/Trace 端口，见 §3.2。
- **意图**：核心模块不依赖具体硬件后端；替换后端 = 新增适配器，零改动核心。
- **要点**：端口只暴露"能力的最小集"；适配器把外部世界（OpenOCD 文本、RDP 帧）翻译成核心认识的类型。Mock 也是适配器。

### 4.2 门面（Facade）
- **位置**：`DeviceController`。
- **意图**：给核心模块一个统一的设备操作入口，屏蔽后端差异。
- **⚠️ 已知代价**：它是"上帝门面"，新能力要改门面+后端+Mock 三处；**触发切分为能力切片（IExecControl/IMemoryAccess/IBreakpointMgmt）的条件是后端 #2 出现**（`ponytail:` 注释已标注）。

### 4.3 观察者（Observer）
- **位置**：`util::EventBus` + 各模块的事件发布（`dal.event`、`flash.progress`、`debug.stateChanged`、`trace.packet`）。
- **意图**：模块间解耦——生产者不感知消费者；GUI/AI 是消费者之一。
- **要点**：异步投递（不阻塞 publish），主题白名单订阅。

### 4.4 状态（State）
- **位置**：`DebugSession`、`FlashController`、`OpenOCDProcessGuard` 三套状态机。
- **意图**：把"当前能做什么、什么操作合法"显式编码。
- **实现形态**：**枚举 + 转移守卫函数**，不用状态类对象化。理由：状态少（≤6）、转移明确，用类会过度设计（`ponytail:` 纪律）。

### 4.5 策略（Strategy）
- **位置**：`IProgrammer`（OpenOCDProgrammer / 未来 DfuProgrammer）、`ITraceSource`（SwoItmSource / 未来 EtmSource）。
- **意图**：同类操作的不同实现，通过**构造注入**在运行时选择。
- **要点**：注入点 = `FlashController(std::unique_ptr<IProgrammer>)`、`TraceController(std::unique_ptr<ITraceSource>)`——这是"留缝"的落地。

### 4.6 工厂 + 注册表（Factory + Registry）
- **位置**：`backendFactory(TargetConfig)` 按 `config.backend` 返回具体后端；`targets/*.json` 是目标模板**注册表**，`ProjectManager` 负责解析成 `TargetConfig`。
- **意图**：把"创建哪个实现"从使用方抽离；目标/调试器新增只加配置与工厂分支。

### 4.7 适配器（Adapter，协议桥）
- **位置**：`OpenOCDAdapter`（端口实现）与 **`McpAdapter`**（外部进程，MCP ↔ JSON-RPC 桥）。
- **意图**：把两个不匹配的协议接口转译对接。
- **要点**：McpAdapter 是"薄协议桥"，因 MCP 规范动荡而独立成进程，随官方 SDK 走（DEVELOPMENT.md 第一性原理第 4 条）。

### 4.8 依赖注入 + 组合根（DI & Composition Root）
- **位置**：`main()` / 服务引导把适配器与模块**构造注入**组装，`ApiRouter` 注册到 `JsonRpcServer`。
- **意图**：依赖显式、可替换、可测试。
- **要点**：不用 DI 框架，构造函数手写注入；测试时把 `MockBackend` 注入即可。

### 4.9 命令路由表（Command Table）
- **位置**：`JsonRpcServer::registerMethod(name, handler)` + `ApiRouter` 注册全部 `namespace.action` 方法。
- **意图**：把"方法名"解耦成可查表的路由，新增能力 = 加一行注册（配合 stub 返回 `-6002` 支撑增量交付）。

### 4.10 值对象（Value Object）
- **位置**：`RegBank`、`Breakpoint`、`FlashProgress`、`TraceConfig`、`CmdResult`。
- **意图**：把协议/命令的结构化为不可变值，不携带状态与身份；跨层传递不担心别名。

### 4.11 接口隔离（Interface Segregation，标注触发）
- **位置**：`DeviceController` 未来的能力切片（§4.2）。
- **要点**：不提前抽象，`ponytail:` 注释写明触发条件——接口隔离是**演进路径**而非起点。

---

## 5. 贯穿性模式（Cross-cutting）

### 5.1 `Result<T>` 错误处理（无异常的 monad）

```cpp
template <typename T> class Result { /* ok / fail(code,msg,data) / isOk / value / error */ };
```

- **意图**：错误显式、可携带结构化 `data`、可序列化为 JSON-RPC `error`（跨进程可用）。
- **规则**：业务方法返回 `Result<T>`；禁止跨模块裸抛异常；异步回调内禁止抛异常（经 EventBus）。
- **演进**：需要强类型错误组合时，可换 `tl::expected`（触发条件见 DEVELOPMENT.md §11.1）。

### 5.2 EventBus 事件驱动

- 主题发布/订阅（§4.3）；载荷为**类型化 C++ 值**（`EventBus<Payload>`），JSON 只在 RPC 边界序列化（PERFORMANCE.md §2.1）。
- 事件与命令分离：**下行命令是同步调用栈，上行事件是异步广播**（§3.3）。

### 5.3 线程模型模式

```
JsonRpcServer 线程（io_context）      ← RPC 请求
DAL 工作线程（telnet + RDP socket）   ← 目标事件
Trace 读线程（SWO 解析）              ← trace 流
Sampler 线程（周期 halt/读PC/resume） ← 采样
EventBus 派发 → 各消费者
```

- **规则**：设备 IO 只在 DAL/Trace/Sampler 线程；业务状态单一互斥体（`ponytail:` 先全局、吞吐量上来再细分）。
- 明确**不用协程**，让"谁在哪个线程"永远可读。

### 5.4 配置分层

`默认值 < 配置文件 < 环境变量 < 命令行参数` —— 每一层用"覆盖"而非"条件分支"，避免 `if(flag) ...` 遍地开花。

### 5.5 RAII 与资源生命周期

- 每个资源有一个**拥有者对象**：进程→`ProcessGuard`、后端→`unique_ptr`、锁→`unique_lock`、socket→连接对象。
- 销毁顺序由**组合与作用域**决定，不靠手动清理；杜绝裸 `new/delete`。

---

## 6. 反模式与刻意简化（ponytail 纪律）

| 简化 | 说明 | 升级触发 |
|---|---|---|
| **上帝门面** `DeviceController` | 单后端可接受 | 后端 #2 出现 → 切能力切片 |
| **单实现接口不抽象** | 只有 DAL 端口因"明确可替换"而抽象；Flash/Trace 是留缝不是实现 | 第二个实现落地时 |
| **不用协程** | 线程模型显式 | 除非性能实测证明异步复杂度值得 |
| **stub 方法（-6002）** | 服务 API 面冻结、模块后填 | 每阶段填实即消失 |
| **单一互斥体** | 状态共享面小 | 吞吐量/并发实测触发细分 |
| **三套状态机用枚举而非类** | 状态少、转移明确 | 状态/转移数 ×2 时再考虑 State 类 |

---

## 7. 语言/模式 ↔ 模块速查表

| 模块 | 主导模式 | 关键 C++ 特性 | 知识文档 |
|---|---|---|---|
| M1 DAL | 端口/适配器 + 门面 + 状态 | RAII、`unique_ptr`、`string_view` | knowledge/openocd.md、gdb-remote-protocol.md、cortex-m.md |
| M2 Flash | 策略 + 状态 | `unique_ptr`（注入）、`function`（进度回调） | knowledge/flash.md |
| M3 Debug | 门面 + 状态 + 值对象 | `optional`、`chrono`、`string_view` | knowledge/cortex-m.md、gdb-remote-protocol.md、elf-dwarf.md |
| M4 Trace/Profiler | 策略 + 观察者 | 线程、`function` | knowledge/perf-analysis.md |
| M5 服务层 | 命令路由 + 适配器 + 组合根 | `function`、`nlohmann::json` | knowledge/json-rpc.md、mcp.md |
| M6 GUI | 观察者（消费端） | 自绘渲染 / 事件回调 | knowledge/gui-workbench.md |
| M7 工程/工具链 | 注册表 + 值对象 | `json`、`string_view` | knowledge/elf-dwarf.md |

---

## 8. 扩展点一览

| 新增能力 | 改哪里 | 走的模式 |
|---|---|---|
| 新调试器（JLink） | 实现 `IDebuggerBackend` + 工厂分支 | 端口/适配器 |
| Bootloader 烧写（DFU） | 实现 `IProgrammer` | 策略 |
| 新 trace 源（ETM/RISC-V） | 实现 `ITraceSource` | 策略 |
| 新 RPC 方法 | `registerMethod` + 模块 handler + 测试 | 命令路由 |
| 新 MCP 工具 | `mcp/tools.yaml` 加一行 | 适配器 |
| 新架构（RISC-V） | 后端 + `ArchInfo` 值对象 | 端口/适配器 + 值对象 |
| 新客户端 | 语言无关，零改动 | 服务边界 |
| 多核/多目标 | 事件载荷加 `domainId` | 数据模型扩展 |

扩展原则：**新增能力优先落在一个"缝"（端口/策略/路由表/注册表）里，而不是改既有模块的公共面。** 这正是第 4 章各模式的综合效果。

---

## 9. 相关文档

- [DEVELOPMENT.md](DEVELOPMENT.md) — 设计原则、约束、路线图
- [IMPLEMENTATION.md](IMPLEMENTATION.md) — 接口契约、实现顺序、EventBus 主题
- [PERFORMANCE.md](PERFORMANCE.md) — 语言层性能优化清单与基准约定
- [knowledge/README.md](knowledge/README.md) — 领域知识索引
