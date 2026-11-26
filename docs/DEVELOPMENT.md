# Sixer — 开发文档

> 基于 OpenOCD 的嵌入式「烧写 + 调试 + 性能分析」一体化平台，headless 服务化架构，
> 支持 Claude Code / Codex 通过 MCP 原生调用。
>
> 文档状态：v0.1（奠基版） · 适用阶段：P0–P4
>
> **实现顺序与接口契约见 [IMPLEMENTATION.md](IMPLEMENTATION.md)。** · **性能指南见 [PERFORMANCE.md](PERFORMANCE.md)。**

---

## 目录

1. [项目概述](#1-项目概述)
2. [设计原则与硬约束](#2-设计原则与硬约束)
3. [技术栈](#3-技术栈)
4. [总体架构](#4-总体架构)
5. [目录结构](#5-目录结构)
6. [模块详细设计](#6-模块详细设计)
7. [接口规范](#7-接口规范)
8. [数据模型](#8-数据模型)
9. [错误码体系](#9-错误码体系)
10. [配置管理](#10-配置管理)
11. [构建与依赖](#11-构建与依赖)
12. [测试策略](#12-测试策略)
13. [开发路线图（增量交付）](#13-开发路线图增量交付)
14. [安全设计](#14-安全设计)
15. [打包与部署](#15-打包与部署)
16. [可观测性与运维](#16-可观测性与运维)
17. [扩展指南](#17-扩展指南)
18. [附录](#18-附录)

---

## 1. 项目概述

### 1.1 定位

**Sixer** 是一个面向嵌入式开发（以 ARM Cortex-M 为首发目标）的桌面级工具平台，对标 Keil µVision 的能力集：

- **烧写**：ELF/HEX/BIN 一键下载，逐扇区进度，擦除/写入/校验全流程可观测。
- **调试**：断点、单步、寄存器/内存视图、反汇编、源码级定位。
- **性能分析**：SWO/ITM 硬件 trace（printf/事件/时间戳）＋ 无硬件依赖的采样 Profiler。

与 Keil 的根本区别（终局原理）：

> **这不是一个 GUI IDE，而是一个 headless 设备控制服务。** GUI 只是客户端之一；
> Claude Code / Codex 通过 MCP 通道消费同样的能力。硬件能力全部收敛为
> 一套结构化 JSON-RPC 服务，任何客户端（GUI/CLI/AI/CI）平等访问。

### 1.2 目标用户

| 用户 | 交互方式 |
|---|---|
| 嵌入式工程师 | Qt GUI（Keil 式工作台） |
| AI 编程代理（Claude Code / Codex） | MCP（stdio + Streamable HTTP） |
| 自动化 / CI | 命令行 `sixer-cli` + 服务 API |
| 第三方集成 | JSON-RPC / HTTP REST |

### 1.3 首发硬件范围（P0 验收）

- 目标：ARM Cortex-M（STM32F1/F4/H7、GD32、NXP LPC 等），通过 OpenOCD 支持的调试器（ST-Link、J-Link、CMSIS-DAP）连接。
- 运行平台：Windows（首发）、macOS、Linux（架构一致，仅打包差异）。

### 1.4 非目标（YAGNI，明确不做）

- 不做编译器（对接 arm-none-eabi-gcc / clang）。
- 不做代码编辑器主体功能（GUI 集成 QScintilla/Editor 库，不自己造）。
- 不做 Linux 主机上的远程 gdb 服务器（首版直连本机 OpenOCD）。
- 不内嵌 QEMU 模拟器（预留接口，Phase 4+ 可选）。

---

## 2. 设计原则与硬约束

### 2.1 第一性原理

1. **服务化是目的，IDE 是手段** —— 一切硬件能力收敛为语言无关的 JSON-RPC 服务。
2. **双通道桥接** —— 批量命令走 OpenOCD telnet(4444)，细粒度调试走 GDB-RDP(3333)，各取所长。
3. **内置性能分析** —— 采样 Profiler 零硬件门槛，SWO/ITM 提供精确 tick 级数据，二者都是"普通 IDE 收费才给"的能力。
4. **协议侧交给生态** —— MCP 规范 2026 年处于大改期，MCP 适配层独立成薄组件，C++ 核心只承诺 JSON-RPC 契约。

### 2.2 约束编译（红黄蓝）

**🔴 红级（违反则崩溃 / 严重 Bug）**
- 禁止在服务主线程 / UI 线程直接做设备 IO（OpenOCD 通信、socket、trace 读）。
- OpenOCD 子进程崩溃、超时、USB 拔线必须被捕获并转为结构化错误，服务本身不得退出。
- 烧写期间禁止并发的目标调试操作（DAL 独占锁），否则擦除窗口内会误读。
- 禁止把 OpenOCD 裸文本输出作为对外 API 的唯一数据通道（必须结构化）。

**🟡 黄级（强烈排斥）**
- 核心层与 GUI 零耦合：GUI 不得 include 核心内部头文件，只走 JSON-RPC。
- 禁止在 DAL 里硬编码调试器品牌（接口化，可换 JLink 原生 SDK / pyOCD）。
- 单个 RPC 方法体禁止超过 ~200 行；超出必须拆服务。
- 禁止在异步回调里抛异常（统一经事件队列中转）。

**🔵 蓝级（偏好）**
- 基线 C++20（C++23 仅在满足触发条件时引入，见 [11.1](#111-顶层-cmake)）；RAII 管理一切资源。
- 统一 `sixer::` 命名空间；类名 `PascalCase`，函数/变量 `camelCase`，常量 `UPPER_SNAKE`。
- 全部代码走 CMake 单入口构建；依赖经 vcpkg/Conan 锁定。
- 日志全部结构化（spdlog），禁止裸 `printf`/`cout` 调试。
- 非平凡逻辑必须伴随一个可运行的 `demo()` / 单测，见 [12 测试策略](#12-测试策略)。

### 2.3 复杂度红线（防过度设计）

- 每个模块只允许一个核心实现 + 一个测试替身（mock），不设多后端并列（除非 DAL 明确要求）。
- 无用户需求前不抽象：interface 至少有两个真实实现才提为抽象类。
- 新功能默认进"增量路线图"（[13](#13-开发路线图增量交付)），不进骨架。

---

## 3. 技术栈

### 3.1 依赖清单

| 组件 | 选型 | 用途 | 版本策略 |
|---|---|---|---|
| 语言 | C++20（基线） | 核心、GUI | 编译器随平台 |
| 构建 | CMake ≥ 3.20 | 全工程 | 锁定 |
| 依赖管理 | vcpkg（推荐）/ Conan | 三方可移植依赖 | manifest 锁定 |
| 序列化 | nlohmann::json | JSON-RPC / 配置 / 工程文件 | 锁定 |
| 网络 | asio（独立版） | TCP/WebSocket 服务与客户端 | 锁定 |
| 日志 | spdlog | 结构化日志 | 锁定 |
| 反汇编 | Capstone | ARM/Thumb 反汇编 | 锁定 |
| ELF/DWARF | LLVM libDebugInfoDWARF（或自研轻量，见 M3） | 源码级映射 | 锁定 |
| GUI（P4） | Qt 6 Widgets + QScintilla | Keil 式工作台 | 随发行版 |
| MCP（P1） | 薄适配器：官方 TS/Python SDK | 桥接 JSON-RPC ↔ MCP | 跟随规范 |
| 外部进程 | OpenOCD（随包分发并锁定版本） | 目标控制 | 版本锁定 |
| 工具链 | arm-none-eabi-*（探测） | 编译 / objcopy | 探测 + 校验 |

### 3.2 语言/工具链边界

- **核心服务**：100% C++，单一二进制 `sixer-core`，无脚本语言运行时依赖。
- **MCP 适配层**：允许使用 Python/TS 官方 SDK（独立小进程，经 stdio/HTTP 连接 core）。
  这是**有意为之**：MCP 规范动荡期，协议侧跟随官方 SDK 是最稳路径，C++ 侧不为此改版。
- **CLI**：C++ 单二进制 `sixer-cli`，复用 core 的 JSON-RPC 客户端库。

---

## 4. 总体架构

### 4.1 架构图

```
┌──────────────────────────────────────────────────────────┐
│  UI 客户端            CLI / CI           AI 代理          │
│  (Qt Workbench)      (sixer-cli)   (Claude Code / Codex) │
└─────────┬──────────────────┬───────────────┬─────────────┘
          │                  │               │  MCP(stdio/HTTP)
          │   JSON-RPC (TCP / WebSocket, localhost, token)
┌─────────┴──────────────────┴───────────────┴─────────────┐
│                  Headless 核心服务 sixer-core            │
│                                                          │
│   ┌─────────────┬───────────┬─────────────┬────────────┐ │
│   │ FlashCtrl   │ DebugSess │ TraceCtrl   │ Sampler    │ │
│   └─────────────┴───────────┴─────────────┴────────────┘ │
│   ┌───────────────────────────────────────────────────┐  │
│   │          设备抽象层 DAL (DeviceController)        │  │
│   │   OpenOcdAdapter: telnet(4444) + RDP(3333)        │  │
│   └───────────────────────────────────────────────────┘  │
│   ┌──────────────┐  ┌───────────────┐  ┌──────────────┐  │
│   │ JsonRpcServer│  │ McpAdapter    │  │ EventBus     │  │
│   └──────────────┘  └───────────────┘  └──────────────┘  │
│   ┌───────────────────────────────────────────────────┐  │
│   │ 基础设施：线程池 · 配置 · 日志 · 错误码 · 工程模型 │  │
│   └───────────────────────────────────────────────────┘  │
└───────────────────────────┬──────────────────────────────┘
                            │ subprocess / TCP
                  ┌─────────┴─────────┐
                  │      OpenOCD      │  telnet:4444 · gdb:3333
                  │   (锁定版本,随包) │
                  └─────────┬─────────┘
                            │ SWD/JTAG
                     ┌──────┴──────┐
                     │  目标 MCU   │ (Cortex-M)
                     └─────────────┘
```

### 4.2 分层职责

| 层 | 职责 | 禁止 |
|---|---|---|
| **适配层 DAL** | 唯一接触 OpenOCD 的层；进程管理、双通道协议、事件上报 | 业务逻辑、GUI 依赖 |
| **核心服务** | Flash/Debug/Trace/Sampler 四大模块，状态机与业务规则 | 直连 OpenOCD、UI |
| **服务层** | JSON-RPC 路由、鉴权、事件推送；MCP 桥接 | 设备逻辑 |
| **客户端** | GUI / CLI / MCP 消费方 | 直连 OpenOCD |

### 4.3 线程模型

```
                  ┌─────────────────────────────────────┐
  RPC 请求 ──────►│ JsonRpcServer (io_context 线程)      │
                  │   └─ 分发到业务模块（经互斥保护）     │
                  ├─────────────────────────────────────┤
  DAL 事件 ──────►│ DAL 工作线程（telnet + RDP socket）   │
  (halted/等)     │   └─ 编码为事件 → EventBus 队列        │
                  ├─────────────────────────────────────┤
  trace 流 ──────►│ Trace 读线程（SWO 解析）              │
                  ├─────────────────────────────────────┤
  sampler ───────►│ Sampler 线程（周期 halt/读PC/resume） │
                  └─────────────────────────────────────┘
                         │  EventBus (无锁队列/条件变量)
                         ▼
              RPC 连接池（每连接一个事件订阅者）
```

- 规则：**设备 IO 只在 DAL / Trace / Sampler 线程发生**；业务状态用单一互斥体保护（先全局后细分，见 `ponytail:` 注释演进路径）。
- 事件推送为异步广播：`debug.stateChanged`、`flash.progress`、`trace.packet`、`profiler.done`。
- 性能：语言层优化清单与基准约定见 [PERFORMANCE.md](PERFORMANCE.md)；事件载荷为 typed 值，JSON 仅在 RPC 边界序列化。

---

## 5. 目录结构

```
Sixer/
├── CMakeLists.txt                # 单入口构建
├── vcpkg.json                    # 依赖清单
├── cmake/                        # 工具链与辅助 cmake 模块
├── src/
│   ├── core/                     # 核心服务（headless）
│   │   ├── main.cpp
│   │   ├── server/               # JSON-RPC、MCP、鉴权
│   │   ├── dal/                  # DeviceController + OpenOcdAdapter
│   │   ├── flash/
│   │   ├── debug/                # DebugSession、RDP 客户端、DWARF、反汇编封装
│   │   ├── trace/                # SWO/ITM 解析
│   │   ├── profiler/             # 采样 Profiler
│   │   ├── project/              # 工程模型（JSON schema）
│   │   └── util/                 # 错误码、日志、线程工具
│   ├── rpc/                      # JSON-RPC 客户端库（core/cli/gui 共享）
│   ├── cli/                      # sixer-cli 入口
│   └── gui/                      # Qt 客户端（Phase 4，独立 CMake target）
├── mcp/                          # 薄 MCP 适配器（Python/TS）
├── targets/                      # 开发板配置模板（OpenOCD cfg 引用 + 元数据）
├── tests/
│   ├── unit/                     # 纯逻辑单测
│   ├── integration/              # 依赖 MockOpenOCD 的端到端
│   └── mocks/openocd/            # MockOpenOCD telnet；GDB-RSP mock 位于 mocks/gdb/
├── docs/
│   ├── DEVELOPMENT.md            # 本文档
│   └── api/                      # JSON-RPC 方法说明（与代码同步生成）
└── packaging/                    # 安装器 / 分发脚本
```

---

## 6. 模块详细设计

### 6.1 M1 设备抽象层 DAL

**职责**：OpenOCD 子进程生命周期 + 双通道通信 + 目标事件上报。全项目唯一直接接触硬件后端的层。

#### 关键接口

```cpp
namespace sixer::dal {

struct TargetEvent {                     // 事件上报
    enum class Type { kConnected, kDisconnected, kHalted, kResumed,
                      kBreakpointHit, kTraceOverflow, kProbeLost, kError };
    Type type;
    uint64_t pc = 0;                     // halted 时有效
    std::string detail;                  // 错误描述
};

// 调试器后端抽象：可替换实现（OpenOCD / JLink / pyOCD）
class IDebuggerBackend {
public:
    virtual ~IDebuggerBackend() = default;
    virtual void connect() = 0;                      // 拉起并握手
    virtual void disconnect() = 0;
    virtual void halt() = 0;
    virtual void resume() = 0;
    virtual void step() = 0;
    virtual void reset(ResetKind t) = 0;             // 软件复位 / 硬件复位
    virtual std::vector<uint8_t> readMemory(addr_t addr, size_t len) = 0;
    virtual void writeMemory(addr_t addr, const uint8_t* d, size_t len) = 0;
    virtual RegisterBank readRegisters() = 0;
    virtual void writeRegister(std::string_view name, uint64_t v) = 0;
    virtual void setBreakpoint(const Breakpoint&) = 0;
    virtual void clearBreakpoint(const Breakpoint&) = 0;
    virtual std::string executeCommand(const std::string& cmd) = 0; // telnet
    virtual void setEventSink(EventSink* sink) = 0;
};

// OpenOCD 后端：telnet(4444) 做命令，RDP(3333) 做调试
class OpenOcdAdapter final : public IDebuggerBackend {
public:
    OpenOcdAdapter(const TargetConfig& cfg, IProcessManager& pm);
    // telnet: executeCommand / 解析结果
    // RDP:    readMemory / halt / 断点 / 事件轮询
};

// 进程看门狗：崩溃/超时/拔线检测 → TargetEvent::ProbeLost
class OpenOcdProcess { /* ... */ };

} // namespace sixer::dal
```

> **寄存器模型（架构无关）**：`RegisterBank` 为命名寄存器列表（`Register{name,width,value}` + `ArchInfo`），
> 一律按名称访问；新增架构（RISC-V 等）只改后端与 ArchInfo。完整定义见 IMPLEMENTATION.md §4.1。
> **上帝门面提示**：`DeviceController` 新能力需改 门面+后端+Mock 三处，后端 #2 时切成能力切片。
```

#### OpenOCD 进程状态机

```
STOPPED ──start()──► STARTING ──握手成功──► READY
  ▲                    │ 失败/超时              │
  └──── stop() ◄───────┴───────────────────────┴── crash/probe lost ──► ERROR
                                                                    │ stop()
                                                                    ▼ STOPPED
```

#### 双通道分工

| 通道 | 端口 | 用途 | 特征 |
|---|---|---|---|
| telnet | 4444（可配） | `program`、`flash write_image`、`trace config`、`reset` | 批量命令，返回文本需解析 |
| GDB-RDP | 3333（可配） | halt/resume/step、读写内存寄存器、断点 | 结构化 packet，低延迟 |

#### 文本解析策略（红级约束的落地）

- 所有 `executeCommand` 结果经 `TelnetOutputParser` 统一解析为结构体（`{ok, stdout, stderr, code}`）。
- 解析失败 → 结构化错误码 `ERR_OPENOCD_PARSE`，禁止把原始文本直出 API。
- **锁定 OpenOCD 版本**（见 [15 打包](#15-打包与部署)）并把关键输出的 golden 样本进测试。

### 6.2 M2 烧写模块 FlashController

**职责**：镜像下载全流程（擦除→写入→校验→复位），逐扇区进度，可取消。

#### 状态机

```
IDLE ──program()──► ERASING ──► WRITING ──► VERIFYING ──► DONE
                     │  any           │           │            │
                     └── cancel()/失败 └───────────┴────────────┴──► FAILED
```

#### 关键接口

```cpp
namespace sixer::flash {

struct FlashOptions {
    std::string imagePath;      // .elf / .hex / .bin
    addr_t baseAddr = 0;        // bin 必填
    bool eraseFirst = true;
    bool verify = true;
    bool resetAfter = true;
    int eraseTimeoutMs = 30000; // 防超大扇区误判
};

struct FlashProgress { size_t sector, totalSectors; size_t bytes, totalBytes; };

// 烧写后端留缝：依赖 IFlashDriver 抽象（首实现 OpenOcdFlashDriver），
// bootloader/DFU/UART-IAP 烧写只实现 IFlashDriver。完整契约见 IMPLEMENTATION.md §5。
class FlashController {
public:
    // 异步：完成经 EventBus 广播 flash.done / flash.failed
    void program(const FlashOptions& opt);
    void cancel();                              // 幂等，中断当前阶段
    bool verify(const std::string& imagePath);  // 仅校验
    FlashInfo getFlashInfo();                   // banks/扇区表（缓存）
};

} // namespace sixer::flash
```

#### 实现路径

| 阶段 | 通道 | 命令 |
|---|---|---|
| 延后首发 | telnet | `program <img> verify reset exit`（单命令路径） |
| 后续精细 | telnet | `flash info` → `flash write_image <img> <addr> erase` → `verify_image <img>`，逐扇区上报 |
| 演进 | RDP | `load` 语义（预留，不优先） |

#### 并发规则

- `FlashController` 运行期间持有 DAL 独占锁，Debug/Trace 的 RPC 返回 `ERR_TARGET_BUSY`。
- `cancel()` 在扇区边界检查；**绝不在擦除中途断线**（会损坏 flash）。

### 6.3 M3 调试模块 DebugSession

**职责**：目标执行控制、断点、寄存器/内存视图、反汇编、源码级映射。

#### 调试会话状态机

```
DISCONNECTED ──attach()──► CONNECTING ──► RUNNING ⇄ HALTED
     ▲                          │            │  step() │
     └──────── detach()/error ◄─┴────────────┴─ STEPPING (临时态)
                                                 └─► RUNNING/HALTED
```

#### 关键接口

```cpp
namespace sixer::debug {

enum class StepMode { Into, Over, OutOf };

struct SourceLocation { std::string file; int line; bool valid; };

class DebugSession {
public:
    void attach(const TargetConfig&);   // 拉起 DAL、装载符号
    void detach();
    void run();
    void halt();
    void step(StepMode m);
    uint64_t readReg(std::string_view name);
    void writeReg(std::string_view name, uint64_t v);
    std::vector<uint8_t> readMem(addr_t, size_t);
    void writeMem(addr_t, const std::vector<uint8_t>&);

    // 断点
    BreakpointId addBreakpoint(addr_t, BreakpointKind kind = Software);  // Z0/Z1/Z2
    void removeBreakpoint(BreakpointId);
    void setEnabled(BreakpointId, bool);

    // 视图
    std::vector<Instr> disassemble(addr_t, size_t count); // Capstone
    SourceLocation resolve(addr_t);                       // DWARF 行表
    std::vector<Symbol> functionAt(addr_t);
    WatchId addWatch(const std::string& expr);            // 简单内存监视
};

} // namespace sixer::debug
```

#### 反汇编（Capstone 封装）

- `Instr{addr, mnemonic, opStr, size, isBranch, thumb}`；Thumb-2 自动切换（依据 T 位 / 符号表 / 上次指令）。
- Cortex-M 专用：硬错误 vector 表识别、`BX/IT` 上下文修正。

#### DWARF / ELF 解析（两案并存）

| 方案 | 场景 | 说明 |
|---|---|---|
| **自研轻量**（首选起步） | P3 源码级 MVP | 只解析 `.debug_line`（地址↔行号）、`.symtab`、`STT_FUNC`，约 1500–2500 行，无 LLVM 依赖 |
| LLVM libDebugInfoDWARF | P4 深度源码级 | 变量定位、内联展开，按需引入 |

#### 断点语义

| BreakpointKind | RDP packet | 用途 |
|---|---|---|
| Software | `Z0`（BKPT 注入） | 默认，不受数量限制，破坏代码窗口注意缓存行 |
| Hardware | `Z1` | flash 内代码断点、关键时序 |
| Write watch | `Z2` | 写数据监视 |
| Read watch | `Z3` | 读数据监视 |

### 6.4 M4 性能分析 TraceController + Sampler

**差异化核心**：免费工具里通常是付费功能。

#### A. TraceController（SWO/ITM）

- 配置：`trace config swo <freq>` + TPIU/ITM 初始化脚本（由 targets 模板提供）。
- 读取：DAL 从 telnet/trace 管道收流，独立 Trace 读线程解析。
- ITM 包解析：
  | Source | 含义 |
  |---|---|
  | stimulus 0 | printf 输出（重定向 `_write`/`ITM_SendChar`） |
  | stimulus 1–31 | 用户事件（时间戳 + 载荷） |
  | DWT | 周期计数 / 事件计数 |
  | TPIU sync | 时钟同步包 |

```cpp
namespace sixer::trace {
struct TracePacket { uint8_t port; uint64_t ts; std::vector<uint8_t> payload; };
// trace 源留缝：依赖 ITraceSource（首实现 SwoItmSource），ETM/RISC-V trace 各自实现。
// 完整契约见 IMPLEMENTATION.md §8。
class TraceController {
    void start(const TraceConfig&);   // cfg: freq, ports mask
    void stop();
    // 订阅：EventBus 事件 trace.packet（流式），或缓冲取快照
};
} // namespace sixer::trace
```

#### B. Sampler（采样）

- 原理：周期 halt → 读 PC → resume；直方图累积 → 函数级占比 → 火焰图数据。
- 校准：用 DWT 周期计数修正采样窗口抖动（Heisenberg 扰动抑制）。
- 输出：`ProfileData{ sampleCount, samples[], frames[] }` → Speedscope / SVG 火焰图。

```cpp
namespace sixer::profiler {
struct ProfileConfig { Duration period = 1ms; bool keepWhileIdle = true; };
struct ProfileData { /* samples: addr → count; frames: 符号化调用链 */ };
class Sampler {
    void start(const ProfileConfig&);
    void stop();
    ProfileData takeSnapshot();   // 清零或保留
};
} // namespace sixer::profiler
```

#### 输出渲染

- JSON 事件流为规范格式；渲染器（火焰图 SVG / Speedscope）在客户端实现，核心只出数据。

### 6.5 M5 服务层 JsonRpcServer + McpAdapter

**职责**：把四大模块能力暴露为语言无关服务；MCP 桥接给 AI。

#### JsonRpcServer

当前交付的最小服务入口是 `sixer_rpc`：它复用同一 Debug/VariableMonitor 核心，
通过 stdio/NDJSON 提供变量调试闭环。下面的 `JsonRpcServer` 契约描述后续完整的
TCP/WebSocket 服务、鉴权和事件广播能力。

```cpp
namespace sixer::server {

struct ServiceConfig {
    uint16_t port = 0;          // 0 = 随机端口（CLI 场景）
    std::string token;          // Bearer token，默认随机生成
    bool enableWebSocket = true;
};

using Handler = std::function<json(const json& params)>;
class JsonRpcServer {
    void start(const ServiceConfig&);
    void stop();
    void registerMethod(std::string name, Handler h);      // 如 "flash.program"
    void notify(std::string event, json params);           // 广播给订阅者
    void setAuth(AuthCheck);                               // token 校验
};
} // namespace sixer::server
```

#### McpAdapter（薄桥）

- 实现语言：Python 官方 SDK（首选）或 TS；进程通过 stdio / HTTP 连 core 的 JSON-RPC。
- 职责：MCP tool schema ↔ JSON-RPC 方法的一一映射 + 权限提示文本注入（`instructions` 字段）。
- **为什么薄桥**：MCP 2026 规范处于大改期（无状态化、`server/discover`、MRTR），
  官方 SDK 由生态维护，Claude/Codex 作为客户端必然跟随；C++ 核心零改动即可跟进。

### 6.6 M6 GUI（Phase 4，独立 target）

- 技术：Qt 6 Widgets + QScintilla（编辑器）。
- 布局（Keil 式）：工程树 | 编辑区 | 反汇编 · 寄存器 · 内存 · Watch · Trace · Profiler 停靠窗。
- **纪律**：GUI 只连 JSON-RPC，零核心耦合。
- 首个 GUI 里程碑：连接服务 → 加载工程 → halt/run/step → 寄存器/内存窗口；烧写能力后续接入。

### 6.7 M7 工程模型 & 工具链

#### 工程文件（JSON）

```jsonc
{
  "schemaVersion": 1,
  "name": "demo",
  "target": {
    "mcu": "STM32F407VG",
    "flashBank": "0x08000000, 0x100000"
  },
  "toolchain": { "compiler": "arm-none-eabi-gcc", "objcopy": "arm-none-eabi-objcopy" },
  "image": { "elf": "build/demo.elf", "hex": "build/demo.hex", "bin": "build/demo.bin" },
  "openocd": { "config": ["target/stm32f4x.cfg", "interface/stlink.cfg"], "adapter_speed_hz": 2000000 },
  "trace": { "swoFreq": 2000000, "ports": [0, 1] }
}
```

- 目标是**AI 能直接生成**该文件（schema 文档化、校验器在 core 内）。

#### 工具链探测

- `ToolchainDetector`：`PATH` 探测 + 版本校验（`arm-none-eabi-gcc --version`），生成 `build` 子命令的默认参数。

### 6.8 M8 基础设施

| 组件 | 设计 |
|---|---|
| 错误码 | 统一 `sixer::Error`，见 [9 错误码](#9-错误码体系) |
| 日志 | spdlog：`trace/debug/info/warn/error`；文件 + 控制台；RPC 请求/响应可脱敏审计 |
| 配置 | JSON 文件 + 环境变量覆盖，schema 校验 |
| 线程工具 | `EventBus`（单生产者多消费者）、`Strand` 串行化、独占锁 RAII 包装 |
| 进程管理 | `IProcessManager` 抽象（本机进程 / 远程 WSL 预留） |

---

## 7. 接口规范

### 7.1 传输与编码

- 传输：TCP（JSON Lines，一请求一行）与 WebSocket 双支持。
- 编码：`JSON-RPC 2.0`；请求/响应/通知/错误 四类消息。
- 鉴权：HTTP 语义 `Authorization: Bearer <token>` 或消息内 `_meta.token`。

### 7.2 方法清单（v0.1）

| 命名空间 | 方法 | 说明 |
|---|---|---|
| `session` | `open` / `close` / `status` | 服务会话 |
| `target` | `connect` / `disconnect` / `identify` / `reset` / `halt` / `run` / `step` | 目标控制与连接后探测 |
| `mem` | `read` / `write` | 内存访问 |
| `reg` | `read` / `write` | 寄存器访问 |
| `bp` | `add` / `remove` / `list` / `setEnabled` | 断点 |
| `flash` | `program` / `verify` / `cancel` / `info` | 烧写 |
| `disasm` | `range` | 反汇编窗口 |
| `src` | `resolveLine` / `resolveAddress` | DWARF 映射 |
| `trace` | `start` / `stop` / `subscribe` / `dump` | SWO/ITM |
| `profile` | `start` / `stop` / `snapshot` | 采样 |
| `project` | `load` / `save` / `validate` | 工程 |
| `system` | `ping` / `version` / `targets.list` | 元信息 |

### 7.3 消息示例

请求：

```json
{"jsonrpc":"2.0","id":1,"method":"flash.program",
 "params":{"image":"build/demo.elf","verify":true}}
```

响应（成功）：

```json
{"jsonrpc":"2.0","id":1,"result":{"ok":true,"bytes":131072,"elapsedMs":4200}}
```

响应（失败，统一结构）：

```json
{"jsonrpc":"2.0","id":1,"error":{"code":-31000,"message":"flash verify mismatch",
 "data":{"sector":12,"expected":"0xAB","got":"0xCD"}}}
```

事件推送（异步）：

```json
{"jsonrpc":"2.0","method":"flash.progress","params":{"sector":7,"totalSectors":64}}
{"jsonrpc":"2.0","method":"debug.stateChanged","params":{"state":"HALTED","pc":134348832}}
```

### 7.4 MCP 工具映射

| MCP tool | JSON-RPC | 危险级别（approval 建议） |
|---|---|---|
| `read_memory` | `mem.read` | auto（只读） |
| `read_registers` | `reg.read` | auto |
| `disassemble` | `disasm.range` | auto |
| `sample_profile` | `profile.start`/`snapshot` | auto |
| `halt` / `run` / `step` | `target.*` | prompt |
| `set_breakpoint` | `bp.add` | prompt |
| `write_memory` / `write_registers` | `mem.write`/`reg.write` | prompt |
| `flash_program` | `flash.program` | **approve（必须人工确认）** |
| `target_reset` | `target.reset` | approve |

### 7.5 约定

- 方法名 `namespace.action`（小写点分）。
- 时间一律 UTC ISO-8601；地址 `uint64` 十六进制字符串 `0x…`。
- 所有方法幂等化：重复 `target.connect` 返回当前状态而非报错。

---

## 8. 数据模型

### 8.1 目标/会话

```jsonc
{ "sessionId": "...", "target": {"probe":"ST-LINK","mcu":"STM32F407VG"},
  "state": "HALTED", "pc": "0x08001234" }
```

### 8.2 断点

```jsonc
{ "id": "bp-1", "addr": "0x08001234", "kind": "hardware",
  "enabled": true, "hitCount": 3, "condition": null }
```

### 8.3 火焰图（ProfileData）

```jsonc
{ "sampleCount": 12453, "period": "1ms",
  "trees": [ { "name": "main", "self": 0.42, "total": 1.0,
               "children": [ { "name": "usb_irq", "self": 0.18, "total": 0.31 } ] } ] }
```

### 8.4 Trace 事件流

```jsonc
{ "ts": 1732432, "port": 1, "type": "event", "payload": {"evt": "frame_ready", "id": 77} }
{ "ts": 1732439, "port": 0, "type": "printf", "text": "boot ok\n" }
```

---

## 9. 错误码体系

统一格式：`code`（整型，负域保留给 JSON-RPC 标准错误）+ `message` + `data`（结构化细节）。

| 区间 | 类别 | 示例 |
|---|---|---|
| `-32700…-32600` | JSON-RPC 标准 | parse error / method not found |
| `-1xxx` | 传输 / DAL | `-1001` openocd 启动失败 · `-1002` 超时 · `-1003` 进程崩溃 · `-1004` 探针丢失 |
| `-2xxx` | 目标 | `-2001` 目标未连接 · `-2002` 未 halt · `-2003` 调试口忙 · `-2004` 内存越界 |
| `-3xxx` | 烧写 | `-3001` 镜像无效 · `-3002` 校验失败 · `-3003` 写入失败 · `-3004` 已被取消 |
| `-4xxx` | trace/profiler | `-4001` 目标不支持 SWO · `-4002` 缓冲区溢出 · `-4003` 采样被禁止（未 halt 权限） |
| `-5xxx` | 服务 / 安全 | `-5001` 鉴权失败 · `-5002` 参数校验失败 · `-5003` 方法未注册 |
| `-6xxx` | 内部 | `-6001` 断言失败 · `-6002` 未实现 |

规则：
- 业务方法**不得**返回裸异常；必须转 `Error{code, message, data}`。
- `data` 携带定位信息（扇区号、地址、期望/实际值），供 AI 直接诊断。

---

## 10. 配置管理

### 10.1 配置文件（`~/.sixer/config.json`）

```jsonc
{
  "service": { "port": 0, "tokenFile": "~/.sixer/token" },
  "openocd": { "exe": "C:/Sixer/openocd/openocd.exe",
               "defaultTargets": ["stm32f407"] },
  "log": { "level": "info", "dir": "~/.sixer/logs" },
  "trace": { "defaultSwoFreq": 2000000 }
}
```

### 10.2 环境变量

| 变量 | 用途 |
|---|---|
| `SIXER_PORT` | 覆盖服务端口 |
| `SIXER_TOKEN` | 覆盖 token（CI 场景） |
| `SIXER_LOG_LEVEL` | 日志级别 |
| `SIXER_OPENOCD` | OpenOCD 可执行路径 |

### 10.3 优先级

`默认值 < 配置文件 < 环境变量 < 命令行参数`

---

## 11. 构建与依赖

### 11.1 顶层 CMake

```
目标：sixer_core（共享库）· sixer-core（可执行）· sixer-cli · sixer-rpc（静态库）
可选：sixer-gui（仅 Qt 存在时）
```

- C++ 标准：`CXX_STANDARD 20`（项目基线，全 target 一致）。
- C++23 升级触发条件（**同时**满足才考虑）：① 内部错误处理明确需要 `std::expected` 且 `tl::expected` 被证明不够；② 全部 CI 工具链（尤其 MSVC）能全量编译且 `-Werror` 不炸；③ 有实际代码验证收益，而非追求新特性。
- 告警即错误（`-Wall -Wextra -Werror`，CI 强制）。
- vcpkg manifest 锁定第三方；`VCPKG_MANIFEST_MODE=ON`。

### 11.2 构建命令（示例）

```bash
# Windows (MSVC)
cmake -S . -B build -G "Visual Studio 17 2022" -DCMAKE_TOOLCHAIN_FILE=.../vcpkg.cmake
cmake --build build --config Release
ctest --test-dir build -C Release

# Linux
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Windows + MSYS2 UCRT64 (MinGW/Ninja) should put the matching runtime first in
`PATH` before configuring or building. A stale STM32/MinGW runtime earlier in
`PATH` can make `cc1plus.exe` fail with `clock_gettime64` even when the source
is correct:

```powershell
$env:Path = 'C:\msys64\ucrt64\bin;C:\msys64\usr\bin;' + $env:Path
cmake -S . -B build2 -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build2 --target sixer_watch
```

The first non-UI variable workflow is exposed by `sixer_watch`:

```text
sixer_watch --openocd <openocd.exe> --config <interface.cfg> \
  --config <target.cfg> --elf <firmware.elf> --var counter \
  [--interval-ms 250] [--telnet-port 4444] [--gdb-port 3333]
```

It attaches through `DebugSession`, loads global ELF symbols, watches the named
variables, and prints periodic memory snapshots. Repeat `--var` to watch more
than one variable and `--config` to pass OpenOCD configuration files in order.
The interval and ports are range-checked; Ctrl+C or SIGTERM stops the polling
loop.

The same headless data path is exposed by `sixer_rpc` as a stdio JSON-RPC 2.0
service. Each input line and output line is one JSON object:

```powershell
'{"jsonrpc":"2.0","id":1,"method":"target.status"}' | .\build2\sixer_rpc.exe
```

The implemented methods are `target.attach`, `target.detach`, `target.status`,
`target.identify`, `target.halt`, `target.run`, `target.step`, `debug.variables`, `watch.add`,
`watch.remove`, and `watch.refresh`. `target.attach` accepts `openocd`, optional
`elf`, `configs`, `telnetPort`, and `gdbPort`; variable snapshots contain a
numeric `value` for values up to eight bytes and a `hex` string for larger
objects. The RPC also exposes `reg.read/write`, `mem.read`, and
`bp.list/add/remove/enable`. Addresses and register values accept decimal
numbers or `0x` strings. TCP/WebSocket transport, token authentication, and
event broadcasting are still pending.

The local browser workbench uses this stdio service through a loopback-only
Node.js bridge. On Windows, double-click `start-sixer.bat` in the repository
root to build `sixer_rpc`, open the browser, and start the bridge. To start it
manually, build `sixer_rpc` and run:

```powershell
node .\src\gui\server.mjs
```

Open `http://127.0.0.1:4173`. Set `SIXER_RPC` if the executable is not at
`build2/sixer_rpc.exe`, or `SIXER_GUI_PORT` to choose a different port. The
workbench covers target connection, run/halt/step, live ELF global-variable
watching, register read/write, memory read, breakpoint management, and fixed
ST-Link / DAP-Link plus STM32F1/F4/H7 configuration presets. After attachment it
calls `target.identify` to display the target, DAP, adapter driver, and raw
OpenOCD output. Chip identification is connection-time probing after a target
cfg has been selected; it is not a cfg-free universal auto-detection mechanism.
The current probe reports OpenOCD's configured target identity, not a guaranteed
exact MCU SKU read from a silicon ID register. The workbench stores connection
form values, watch names, theme, and refresh interval in
browser local storage. This browser workbench is the current minimum Debug UI
delivery.
The Node bridge has one shared debug session and is intended for one local
operator. Qt 6 remains a later desktop client; source editing, Trace,
Profiler, and flashing have no functional UI yet.

### 11.3 CI（GitHub Actions / GitLab CI）

- 矩阵：Windows / Ubuntu / macOS × Release/Debug。
- 门禁：`ctest` 全绿 + 无新告警 + 覆盖率不降（核心模块 ≥ 70%）。
- MockOpenOCD 集成测试始终跑（无需硬件）。

---

## 12. 测试策略

### 12.1 测试金字塔

| 层 | 内容 | 是否需要硬件 |
|---|---|---|
| 单元测试 | 状态机、解析器、JSON-RPC、DWARF 行表、错误码 | 否 |
| 集成测试 | Debug 优先：connect→halt/continue/step→寄存器与内存读写→断点；Flash 烧写链路延期 | 否 |
| 硬件测试 | 真实开发板 smoke（按目标模板跑） | 是（可选 CI 硬件池） |

### 12.2 MockOpenOCD（关键测试基础设施）

- 当前实现：迷你 TCP server，仅提供 **telnet(4444)**；用于执行控制和错误注入。
- Debug 数据面：独立 **RDP/GDB server(3333)** mock 已加入，覆盖当前客户端实现的寄存器、内存与断点协议；六个 Debug 测试目标已构建且 CTest 6/6 通过。Flash 烧写集成验收延期，真实硬件仍待设备。
- 能力：
  - telnet 侧：响应 `program`/`flash write_image`/`verify_image`/`trace config`，可控注入失败/延迟。
  - RDP 侧：实现 `g/P/m/M/Z0/Z1/Z2/Z3` 与 `z0/z1/z2/z3` 的脚本化虚拟目标（寄存器、内存镜像、断点表）；`?`、`G`、`s`、`c`、`qSupported` 待后续扩展。
- 价值：核心服务在无硬件环境全链路可测；CI 稳定性；行为可复现。

### 12.3 自检约定（对应蓝级约束）

- 非平凡逻辑（解析器、状态机、RDP 打包/解包、采样统计）必须带一个 `demo()`/`assert` 自检或 `test_*.cpp`。
- 新增 RPC 方法 → 必须有对应集成用例 + OpenAPI/MCP 描述同步。

### 12.4 测试数据

- `tests/mocks/openocd/golden/` 存放 OpenOCD 关键输出样本（版本锁定配套）。

---

## 13. 开发路线图（增量交付）

> 每个阶段交付可运行、可验收的东西。**阶段边界即合并门禁。**

### P0 — 骨架 + Debug 执行控制（~2 周）
- [ ] CMake 单入口、CI 骨架、`Error/Result/Status`、`SIXER_LOG`、`EventBus`、`ThreadPool/Strand`
- [ ] `OpenOcdAdapter`：子进程（`OpenOcdProcess`）+ telnet(4444) + `TelnetOutputParser`
- [ ] `DeviceController` 门面：连接、halt/resume/step、soft/hard reset
- [ ] M7 最小子集：`ProjectFile` + `ToTargetConfig()`
- [ ] MockOpenOCD（当前为 telnet 侧）覆盖执行控制与错误注入
- [ ] `sixer-cli debug` 基础命令打通
- ✅ **验收**：Mock 完成 `connect → halt → resume → step → reset → disconnect`；真实硬件验收列为设备具备后的集成门槛。

### P1 — Debug 数据面 + 服务化（~2–3 周）
- [x] GDB-RSP 客户端（`g/P/m/M/Z0-Z3` 及对应清除包）接入 DAL；最小 RDP mock 与集成测试已加入，Debug 测试 CTest 6/6 通过
- [x] `DebugSession` 基础状态机、执行控制、断点管理、寄存器/内存读写已实现；step-over/out、反汇编和源码符号定位未实现，Mock/CTest 已通过
- [x] `VariableMonitor` 已支持 ELF 全局变量、watch/unwatch、调用方主动 `refresh()`，以及后台固定周期刷新和回调推送；最小 stdio/NDJSON RPC 已通过 `sixer_rpc` 暴露
- [x] 最小变量调试 RPC：`target.attach/detach/status/halt/run/step`、`debug.variables`、`watch.add/remove/refresh`
- [x] `sixer_rpc` 已增加 `mem.read`、`reg.read/write`、`bp.list/add/remove/enable`
- [x] 本机浏览器 Debug 工作台已提供连接、变量监视、寄存器、内存和断点视图
- [x] 连接设置支持通过“浏览”按钮选择 OpenOCD 可执行文件和 ELF 文件；仍支持手动输入，选择结果保存在本地设置中
- [x] 连接设置改为 ST-Link / DAP-Link 与 STM32F1/F4/H7 预设，连接后通过 `target.identify` 读取目标、DAP、适配器和 flash 信息
- [ ] 完整 `JsonRpcServer`（TCP+WebSocket）+ token 鉴权 + 事件广播
- ⏳ **剩余验收**：真实硬件完成连接、暂停/继续/单步、变量实时刷新、读写寄存器/内存和断点管理；完整网络服务、鉴权、事件推送和 Qt 桌面客户端仍待实现。

### P2 — MCP 与调试增强（~3–4 周）
- [ ] `McpAdapter`（Python 薄桥）：映射上面方法为 MCP tools
- [ ] Claude Code 与 Codex 各一份接入配置示例（含 approval 矩阵）
- [ ] Capstone 反汇编封装（Thumb-2）
- [ ] Sampler 采样 → 火焰图 JSON
- ✅ **验收**：在 Claude Code/Codex 通过 MCP 完成 `连接 → halt → 读内存 → 设断点 → 复位`；CLI 可生成采样火焰图。

### P3 — 烧写与分析能力（按需排期）
- [ ] `FlashController`：program/verify/cancel，补充镜像校验与进度事件
- [ ] `sixer-cli flash <img>` 打通
- [ ] SWO/ITM 解析 + TraceController + trace 事件流
- [ ] 轻量 DWARF（行表 + 符号）→ 源码级定位
- [ ] `sixer-cli profile --flamegraph out.svg`
- ✅ **验收**：Mock 完成烧写流程；具备真实目标后验证擦除、写入、校验；Trace/源码级按目标硬件能力分别验收。

### P4 — GUI 与增强（弹性）
- [x] 浏览器 Debug 工作台（连接、执行控制、变量监视、寄存器、内存、断点、主题与响应式布局）
- [x] 浏览器工作台提供探针/芯片预设和连接后目标识别；烧写界面仍延期
- [ ] Qt 工作台（连接 → 调试 → 烧写 → Trace/Profiler 面板）
- [ ] 工程文件 schema 完整化 + 校验器
- [ ] 多核/多实例 DAL；JLink 原生后端（可选）；ETM（可选）

### 里程碑回顾点
- P2 结束时评审：**MCP 薄桥 vs 官方 C++ SDK** 的取舍（依据当时 SDK tier/规范符合度）。
- P3 结束时评审：**自研 DWARF vs LLVM** 的取舍（依据源码级需求的复杂度）。

---

## 14. 安全设计

### 14.1 本地服务安全

- 服务仅监听 `127.0.0.1`（默认）；对外暴露需显式 `--host` + 说明风险。
- Token：首次启动随机生成并写入 `~/.sixer/token`（权限 0600）；`SIXER_TOKEN` 覆盖。
- 所有写/危险操作（flash、write_memory、reset）在服务端二次校验参数（地址边界、镜像可解析）。

### 14.2 AI 代理权限模型（复用 MCP 生态能力）

- Claude Code：per-tool 审批；烧写/复位设为"每次确认"。
- Codex：`config.toml` 中 `enabled_tools` 白名单 + `tools.<t>.approval_mode`。
- 服务端可加**操作审计日志**（谁、何时、调了哪个方法、参数摘要），供事后追溯。

### 14.3 信任边界

- 目标固件内容（镜像）不信任：烧写前校验 ELF 结构、扇区边界，防恶意镜像打坏配置。
- OpenOCD 配置文件视为受信任（随包分发），用户自加 cfg 需用户确认。

---

## 15. 打包与部署

### 15.1 分发结构

```
dist/Sixer-<ver>-<os>/           # 或 .msi / .dmg / .AppImage
├── bin/
│   ├── sixer-core(.exe)         # 服务
│   ├── sixer-cli(.exe)          # 命令行
│   └── sixer-gui(.exe)          # Phase 4+
├── openocd/                     # 锁定版本，含 libusb 等运行时
│   ├── openocd(.exe)
│   ├── scripts/                 # tcl 脚本（随版本固定）
│   └── share/                   # target/interface cfg
├── mcp/                         # Python 薄桥 + requirements.txt
├── targets/                     # Sixer 目标模板（引用 openocd cfg + 元数据）
└── etc/example_config.json
```

### 15.2 OpenOCD 版本锁定（红级约束的配套）

- 打包时固定 OpenOCD 版本，并把关键命令输出的 golden 样本归档到 `tests/…/golden/`。
- 升级 OpenOCD = 一个显式的 release 动作（跑 golden 回归），而不是隐性跟随系统安装。

### 15.3 安装器

- Windows：MSIX / Qt Installer Framework。
- macOS：`.dmg` + 签名（开发者要求时）。
- Linux：AppImage / 系统包（后续）。

---

## 16. 可观测性与运维

### 16.1 诊断命令

- `sixer-cli system.ping` / `system.version`：健康检查。
- `sixer-cli target.status`：当前 DAL/目标状态。
- `sixer-cli logs dump`：归档当日日志。

### 16.2 日志规范

- 结构：`{ts, level, scope, msg, data{}}`（data 可选结构化载荷）。
- scope：`dal/openocd`、`flash`、`debug`、`trace`、`server/mcp`。
- 敏感信息（token、完整镜像内容）默认不落盘。

### 16.3 故障自愈

- DAL 探针丢失 → 广播 `target.probeLost` → 尝试重连（可配次数）→ 失败转 ERROR 并保留现场日志。
- 服务崩溃恢复：token/端口持久化，客户端可自动重连。

---

## 17. 扩展指南

### 17.1 新增一个 RPC 方法（5 步）

1. 在对应模块实现业务函数（纯 C++，无 RPC 知识）。
2. 在 `JsonRpcServer` 注册：`registerMethod("flash.cancel", ...)`。
3. 参数用 nlohmann::json 解构 + `err_validate` 校验 → 错误码 `-5xxx`。
4. 补 `tests/integration` 用例（经 MockOpenOCD）。
5. 同步更新 `docs/api/` 与 MCP 工具映射表。

### 17.2 新增一个 MCP 工具

- 在薄桥映射表中加一行：`tool_name → rpc_method` + approval 级别 + 描述文本。
- 描述的 `instructions` 字段要写清**何时用、危险在哪**（AI 依赖它做决策）。

### 17.3 接入新调试器（如 JLink 原生 SDK）

1. 实现 `IDebuggerBackend` 新类（`JLinkBackend`）。
2. 在 `TargetConfig` 加 `backend` 字段 + 探测逻辑。
3. 用 MockOpenOCD 的集成测试换成 `MockBackend`（同一套用例跑两边）。
4. 核心/服务层**零改动**——这正是 DAL 抽象的验收条件。

### 17.4 新增目标板

- `targets/<mcu>.json`：描述 flash bank、OpenOCD cfg 引用、trace 引脚/频率、复位方式。
- 校验器保证与 schema 一致，CI 校验全部模板可解析。

---

## 18. 附录

### 18.1 术语表

| 术语 | 含义 |
|---|---|
| DAL | 设备抽象层，OpenOCD 唯一接触点 |
| RDP | GDB Remote Serial Protocol |
| SWO / ITM / TPIU / DWT | ARM 调试/跟踪宏单元 |
| MCP | Model Context Protocol，AI 工具协议 |
| MockOpenOCD | 本地模拟 OpenOCD 的测试服务 |

### 18.2 参考

- OpenOCD 文档（`target`/`flash`/`trace` 命令参考）
- GDB Remote Serial Protocol 规范
- MCP 规范与官方 SDK（stdio / Streamable HTTP）
- Codex MCP 配置（`~/.codex/config.toml`）

### 18.3 文档维护约定

- 本文件是**唯一真源**；接口部分与代码同步更新（RPC 方法表、MCP 映射、错误码表）。
- 每次合并新阶段，更新 [13 路线图](#13-开发路线图增量交付) 勾选与"里程碑回顾点"结论。
