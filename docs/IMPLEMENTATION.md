  # Sixer — 模块实现顺序与接口契约

> 本文档是 **实现层契约**，与设计文档 `DEVELOPMENT.md` 互补：
> 设计文档管"为什么这么设计"，本文档管"按什么顺序实现、每个模块要实现哪些接口"。
>
> **核心原则：接口先行，实现后填。**
> 服务层完整 API 面在 P1 冻结为契约；当前已先落地最小 stdio/NDJSON JSON-RPC
> 入口（`sixer_rpc`）和变量监视方法，TCP/WebSocket、鉴权、事件广播及完整业务面
> 按阶段继续填实。GUI / AI / CLI 从一开始就面向稳定契约开发。

---

## 目录

1. [开发总顺序](#1-开发总顺序)
2. [接口契约总则](#2-接口契约总则)
3. [M8 基础设施](#3-m8-基础设施)
4. [M1 设备抽象层 DAL](#4-m1-设备抽象层-dal)
5. [M2 烧写模块 Flash](#5-m2-烧写模块-flash)
6. [M5 服务层](#6-m5-服务层)
7. [M3 调试模块 Debug](#7-m3-调试模块-debug)
8. [M4 性能分析 Trace / Sampler](#8-m4-性能分析-trace--sampler)
9. [M7 工程模型与工具链](#9-m7-工程模型与工具链)
10. [M6 GUI（Phase 4）](#10-m6-guiphase-4)
11. [模块间契约（EventBus 主题 + 依赖矩阵）](#11-模块间契约eventbus-主题--依赖矩阵)
12. [实现顺序检查表](#12-实现顺序检查表)

---

## 1. 开发总顺序

### 1.1 依赖拓扑

```
M8 基础设施（零依赖）
  └─► M1 DAL            （唯一接触 OpenOCD）
        ├─► M2 Flash
        ├─► M3 Debug     （+ disasm / dwarf 子模块）
        ├─► M4 Trace/Sampler
        └─► M7 Project   （复用 M1 的 TargetConfig 类型）
M5 服务层（依赖 M2/M3/M4/M7 的模块 API）
  ├─► M6 GUI
  └─► McpAdapter（薄桥，独立进程）
```

### 1.2 八步实现顺序（对应路线图 P0–P4）

| 步 | 阶段 | 内容 | 前置 | 产出 |
|---|---|---|---|---|
| **S1** | P0 | M8 基础设施：错误模型、日志、EventBus、线程 | 无 | 可复用的 `sixer::*` |
| **S2** | P0 | M1 DAL 骨架：`TargetConfig/IDebuggerBackend/OpenOcdAdapter(telnet)` + `OpenOcdProcess` + 解析器 | S1 | 目标连接能力 + MockOpenOCD(telnet) |
| **S3** | P0 | M3 Debug 最小闭环：halt/resume/step/soft reset/hard reset（经 telnet） | S2 | Mock 流程已通过 CTest；真实硬件待设备验收 |
| **S4** | P1 | M1 RDP + M3 Debug 数据能力：寄存器/内存/断点 + `DebugSession` | S2,S3 | GDB-RSP DAL、最小 RDP mock、集成测试及 `DebugSession` 基础实现已通过 CTest；真实硬件待验收 |
| **S5** | P1 | M5 服务层：`JsonRpcServer` + 鉴权 + 事件；未完成方法注册为 stub | S3,S4 | Debug API 可调用 |
| **S6** | P2 | M5 McpAdapter：MCP tools ↔ JSON-RPC；M3 disasm + Sampler | S5 | AI/CLI 可用的调试工作流 |
| **S7** | P3 | M2 Flash（延期）+ M4 Trace（SWO/ITM）+ 源码级符号定位 | S2,S4 | 烧写与分析能力补齐 |
| **S8** | P4 | M7 完整工程模型 + M6 GUI | S6,S7 | 浏览器 Debug 工作台已交付；Qt 式完整工作台后续 |

> M7 的**最小子集**（从工程/参数生成 `TargetConfig`）提前到 S2 一起做；
> 工具链探测（`ToolchainDetector`）推迟到 P4，无构建集成不需要。

### 1.3 关键顺序理由

- **DAL 先于一切业务模块**：M2/M3/M4 全部消费同一套 `DeviceController` 门面，接口先稳定，各模块并行开发不互相阻塞。
- **服务层先于完整业务实现**：stub 机制让 API 面冻结，AI/GUI/CLI 不必等模块做完。
- **Debug 先行**：先用 telnet 打通低成本执行控制，再以 OpenOCD GDB server 完成数据访问与断点；烧写推迟到 Debug 工作流稳定后。
- **trace 放最后**：它依赖调试链路稳定，且 mock 成本最高。

---

## 2. 接口契约总则

1. **命名空间**：模块均入 `sixer::<module>::`；接口名 `PascalCase`，方法 `camelCase`。
2. **错误传递**：业务方法返回 `sixer::Result<T>`；禁止跨模块裸抛异常；异步回调内禁止抛异常（经 EventBus 中转）。跨进程边界一律转 JSON-RPC 错误码。
3. **线程规则**：设备 IO 只在 DAL/Trace/Sampler 线程；业务状态单一互斥体保护（先全局、吞吐量上来再细分，见 `ponytail:` 注释）。
4. **RAII**：进程、socket、trace 缓冲等资源全部 RAII 管理。
5. **接口最小化**：每个接口只列出本阶段需要的抽象；无真实双实现的抽象类不引入（`IDebuggerBackend` 是例外，因 DAL 明确要求可替换）。
6. **事件一律异步**：状态变化经 `EventBus` 广播，不回调阻塞调用方。
7. 所有 `Result<>` 错误码见 `DEVELOPMENT.md §9 错误码体系`。
8. **寄存器一律按名称访问**（`std::string_view`）；索引仅作为 GDB-RDP 协议内部表示，不出 DAL。
9. **事件载荷为类型化 C++ 值**；JSON 序列化只发生在 RPC 边界（见 PERFORMANCE.md §2.1）。

---

## 3. M8 基础设施

**阶段**：S1 · **依赖**：无 · **测试**：纯单测

### 3.1 接口清单

```cpp
namespace sixer {

// ---- 错误模型（全项目唯一错误表示）----
struct Error {
    int code;                // 见错误码表：-1xxx..-6xxx
    std::string message;
    nlohmann::json data;     // 结构化详情（扇区号/地址/期望值等），供 AI 诊断
};

// 业务返回值。禁止裸异常跨模块。
// 可选：如需 std::expected 语义，此处实现内部等价即可（C++20 下不依赖 <expected>）。
template <typename T> class Result {
public:
    static Result ok(T value);
    static Result fail(Error err);
    static Result fail(int code, std::string msg, nlohmann::json data = {});

    bool isOk() const;
    T& value();              // 未检查或 !ok 时断言（debug）
    Error& error();
    T takeValue();           // 移动语义，检查后调用
};

using Status = Result<std::monostate>;   // 无值业务方法

// ---- 日志（spdlog 封装）----
// 用法：SIXER_LOGI("flash", "write sector {}", n);
// 结构：{ts, level, scope, msg, data{}}
// scope 固定值：dal/debug/flash/trace/profiler/server/mcp/project
#define SIXER_LOG(scope, level, ...)  /* 封装 spdlog，附 scope */

// ---- 事件总线（typed，性能导向）----
namespace util {

using SubscriptionId = uint64_t;

// 每个主题一个 EventBus<Payload>：类型安全、零 JSON 开销。
// 性能纪律（PERFORMANCE.md §2.1）：载荷是类型化 C++ 值，JSON 序列化只发生在 RPC 边界；
// 高频主题（trace.packet）经批量订阅 + 环形缓冲，不逐包回调。
template <typename Payload>
class EventBus {
public:
    SubscriptionId subscribe(std::function<void(const Payload&)> cb);
    // 批量投递（高频主题专用）：攒满 batch 或 flush 时一次回调
    SubscriptionId subscribeBatched(std::function<void(const Payload* batch, size_t n)> cb,
                                    size_t batch = 64);
    void unsubscribe(SubscriptionId id);
    void publish(const Payload& evt);   // 入队，返回立即
};

// ---- 线程原语 ----
// EventBus 派发循环 + 线程池；Strand（串行化）用于同模块内操作排队
class ThreadPool { /* submit(Fn) */ };
class Strand { /* wrap(Fn) */ };

// ---- JSON 工具 ----
namespace jsonutil {
Result<nlohmann::json> parse(std::string_view text);        // 失败 → -5002
void requireField(const nlohmann::json& j, std::string_view k); // 失败抛 → 上层转 -5002
}

} // namespace sixer
```

### 3.2 实现子步骤

1. `Error` / `Result<T>` + 错误码常量表（`ErrorCodes.h`）。
2. spdlog 接入：控制台 + 滚动文件，`SIXER_LOG` 宏。
3. `EventBus`：无锁队列 + 每订阅者派发线程（首版简化：单派发线程）。
4. `ThreadPool` / `Strand`（asio 的 strand 语义封装）。

### 3.3 验收

单测覆盖：`Result` 检查语义、EventBus 乱序/退订、错误码序列化到 JSON。

---

## 4. M1 设备抽象层 DAL

**阶段**：S2（telnet）→ S4（GDB-RSP）· **依赖**：M8 · **测试**：MockOpenOCD 提供 telnet；独立 GDB-RSP mock 已加入并通过 CTest（6/6）

### 4.1 接口清单

```cpp
namespace sixer::dal {

// ---- 目标连接配置（来自 targets/ 模板或用户覆盖）----
struct TargetConfig {
    std::string backend = "openocd";        // 预留: "jlink"
    std::string executable;                 // openocd 可执行路径
    std::vector<std::string> openocd_args;   // {"-f","interface/...","-f","target/..."}
    uint16_t telnet_port = 4444;
    uint16_t gdb_port = 3333;
    uint32_t adapter_speed_hz = 2000000;
    std::chrono::milliseconds connect_timeout{30000};
    std::chrono::milliseconds cmd_timeout{30000};
};

// ---- 目标事件（DAL → 上层）----
struct TargetEvent {
    enum class Type { kConnected, kDisconnected, kHalted, kResumed,
                      kBreakpointHit, kTraceOverflow, kProbeLost, kError };
    Type type;
    uint64_t pc = 0;              // halted / breakpoint 时
    std::string detail;
};

// ---- 寄存器模型（架构无关：按名称访问，DAL 以上全部通用）----
// 寄存器名与顺序由后端从目标描述上报（GDB-RDP 的 qXfer:features:read / 静态目标表）。
// 新增架构（RISC-V/Xtensa/Cortex-A）只改后端与 ArchInfo，不动任何上层代码。
struct Register { std::string name; uint8_t width; uint64_t value; };
struct ArchInfo {
    std::string isa;                   // "cortex-m" | "riscv32" | ...
    uint8_t ptr_size = 4;
    std::vector<std::string> core_regs; // 核心寄存器名序（含 pc/sp/xpsr…）
};
struct RegisterBank {
    ArchInfo arch;
    std::vector<Register> regs;             // 按 core_regs 顺序
    std::optional<uint64_t> get(std::string_view name) const; // 未知名 → nullopt
    std::optional<uint64_t> get(size_t idx) const;
    bool set(std::string_view name, uint64_t v);
};

// ---- 断点描述（DAL 与 Debug 共用）----
struct Breakpoint {
    enum class Kind { kSoftware, kHardware, kReadWatch, kWriteWatch };
    uint64_t addr; uint32_t length = 2; Kind kind = Kind::kSoftware;
};

enum class ResetKind { kSoft, kHard };

// ---- 调试器后端抽象：新调试器（JLink/pyOCD）只需实现本接口 ----
class IDebuggerBackend {
public:
    virtual ~IDebuggerBackend() = default;
    virtual void connect() = 0;
    virtual void disconnect() = 0;
    virtual void halt() = 0;
    virtual void resume() = 0;
    virtual void step() = 0;
    virtual void reset(ResetKind t) = 0;
    virtual std::vector<uint8_t> readMemory(uint64_t addr, size_t len) = 0;
    virtual void writeMemory(uint64_t addr, const uint8_t* data, size_t len) = 0;
    virtual RegisterBank readRegisters() = 0;
    virtual void writeRegister(std::string_view name, uint64_t value) = 0;
    virtual void setBreakpoint(const Breakpoint& bp) = 0;
    virtual void clearBreakpoint(const Breakpoint& bp) = 0;
    virtual Result<std::string> executeCommand(const std::string& cmd) = 0; // telnet
    virtual void setEventSink(std::function<void(const TargetEvent&)> sink) = 0;
};

// ---- OpenOCD 后端（唯一实现，S2 只做 telnet 部分）----
class OpenOcdAdapter final : public IDebuggerBackend { /* ... */ };

// ---- 进程看门狗 ----
class OpenOcdProcess {
public:
    Result<> start(const TargetConfig& cfg);   // 拉起 + 等端口就绪
    void stop();                               // 优雅退出，超时强杀
    bool isAlive() const;
    // 崩溃/拔线 → 触发 ProbeLost 事件（可配自动重连次数）
};

// ---- telnet 输出解析（红级约束落地：禁止原始文本出 DAL）----
struct TelnetResponse { bool ok; std::string output; std::string error_text; int code; };
class TelnetOutputParser {
public:
    static Result<TelnetResponse> parse(const std::string& raw);
};

// ---- 统一门面：M2/M3/M4 只认它 ----
// ponytail: 上帝门面——新调试能力需同步改 门面+后端+Mock 三处。
// 单个后端可接受；后端 #2 出现时切成能力切片
// (IExecControl/IMemoryAccess/IBreakpointMgmt/ICommandChannel)，现在不抽象。
class DeviceController {
public:
    Result<> connect(const TargetConfig&);
    Result<> disconnect();
    bool isConnected() const;

    // 命令通道
    Result<TelnetResponse> executeCommand(const std::string& cmd);
    // 基础执行控制由 OpenOCD telnet 命令实现；数据访问/断点待 S4 RDP 阶段。
    Result<std::vector<uint8_t>> readMemory(uint64_t addr, size_t len);
    Result<> writeMemory(uint64_t addr, const std::vector<uint8_t>& data);
    Result<RegisterBank> readRegisters();
    Result<> writeRegister(std::string_view name, uint64_t v);
    Result<> halt(); Result<> run(); Result<> step(); Result<> reset(ResetType);
    Result<> setBreakpoint(const Breakpoint&);
    Result<> clearBreakpoint(const Breakpoint&);

    // 事件订阅
    SubscriptionId onEvent(std::function<void(const TargetEvent&)> cb);

    // 独占锁：烧写期间锁住调试/trace（红级约束）
    std::unique_lock<std::mutex> acquireExclusive(std::chrono::milliseconds wait);
};

} // namespace sixer::dal
```

### 4.2 实现子步骤（S2 拆分为 6 个子任务）

#### S2.1 — 数据类型 + TelnetOutputParser + Golden 样本

**产出**：`src/core/dal/TargetConfig.h`, `TargetEvent.h`, `RegisterBank.h`, `Breakpoint.h`, `TelnetResponse.h`, `TelnetOutputParser.h/.cpp`

- `TargetConfig` / `TargetEvent` / `Register{name,width,value}` / `ArchInfo` / `RegisterBank` / `Breakpoint` / `TelnetResponse` — 纯数据类型，零逻辑。
- `TelnetOutputParser::Parse()` — 把 OpenOCD telnet 原始输出解析为 `TelnetResponse{ok, stdout_, stderr_, code}`。
- 收集关键 OpenOCD 输出的 golden 样本到 `tests/mocks/openocd/golden/`（`flash info`、`program` 成功/失败、`halt` 等）。
- **验收**：Golden 样本全部解析正确；解析失败返回结构化错误码而非原始文本。

#### S2.2 — OpenOcdProcess

**产出**：`src/core/dal/OpenOcdProcess.h/.cpp`

- `Start(cfg)` — 拉起 OpenOCD 子进程 + 轮询 telnet 端口直到就绪或超时。
- `Stop()` — 优雅退出，超时强杀。
- `IsAlive()` — 进程存活检查。
- 崩溃/异常退出 → 触发 `TargetEvent::ProbeLost`（经 event sink 回调）。
- 状态机：`STOPPED → STARTING → READY → ERROR`。
- **验收**：启动成功/超时/崩溃三条路径均可测；`Stop()` 后进程已退出。

#### S2.3 — OpenOcdAdapter（telnet）+ DeviceController 门面

**产出**：`src/core/dal/OpenOcdAdapter.h/.cpp`, `DeviceController.h/.cpp`

- `OpenOcdAdapter` 实现 `IDebuggerBackend`：
  - `Connect()/Disconnect()` — telnet socket 生命周期。
  - `ExecuteCommand()` — 经 telnet 发命令 → `TelnetOutputParser` 结构化返回。
  - `SetEventSink()` — 事件回调注册。
  - 执行控制（`Halt/Resume/Step/Reset`）→ 映射 OpenOCD telnet 命令；需连接后调用。
  - 内存/寄存器/断点 → **返回 -6002 未实现**，待 S4 RDP 阶段。
- `DeviceController` 门面：
  - 包装 `OpenOcdAdapter` + `OpenOcdProcess`。
  - 执行控制命令透传；尚未实现的数据访问/断点返回 stub（-6002）。
  - `OnEvent()` 订阅 + `AcquireExclusive()` 独占锁。
- **验收**：Mock 上 `Connect → ExecuteCommand/Halt/Resume/Step/Reset → Disconnect` 全链路通；未连接调用返回目标未连接错误。

#### S2.4 — M7 最小子集：ProjectFile + toTargetConfig

**产出**：`src/core/project/ProjectFile.h`, `ProjectManager.h/.cpp`（最小版）

- `ProjectFile` 数据类型（与 §6.7 JSON schema 1:1）。
- `ProjectManager::ToTargetConfig(ProjectFile) → dal::TargetConfig` — 工程配置 → DAL 连接配置的映射。
- 不包含 `Load/Save/Validate`（推迟到 S8）。
- **验收**：`ToTargetConfig` 正确展开默认端口、adapter speed、OpenOCD 参数。

#### S2.5 — MockOpenOCD（telnet 端）

**产出**：`tests/mocks/openocd/MockOpenOCD.h/.cpp`

- 迷你 TCP server，监听 4444。
- 响应预定义命令（`flash info` / `program` / `halt` / `reset` 等）返回对应的 golden 输出。
- 支持脚本化注入失败/延迟（测试 error path）。
- 命令行可独立启动（`./mock_openocd --port 4444`）。
- **验收**：`telnet localhost 4444` 后输入命令得到预期 golden 输出；注入失败场景返回错误。

#### S2.6 — 集成测试（全链路连通）

**产出**：`tests/integration/test_dal_telnet.cpp`

- 启动 MockOpenOCD → 构造 `TargetConfig` → `OpenOcdProcess` 假连 → `OpenOcdAdapter::ExecuteCommand` → 解析 → 断言。
- 覆盖：正常命令往返、超时、进程崩溃、解析失败四条路径。
- `DeviceController` 门面完整走一遍：`Connect → ExecuteCommand → Disconnect`。
- **验收**：`ctest` 全部通过（无需硬件）。

#### 依赖图与执行顺序

```
S1 (M8 基础设施)
 │
 ├─► S2.1 (数据类型 + Parser + Golden)
 │      │
 │      ├─► S2.2 (OpenOcdProcess)
 │      │      │
 │      │      └─► S2.3 (Adapter + DeviceController)
 │      │             │
 │      │             └─► S2.6 (集成测试)
 │      │
 │      ├─► S2.4 (M7 最小子集)
 │      │
 │      └─► S2.5 (MockOpenOCD telnet)
 │             │
 │             └─► S2.6 (集成测试)
```

**建议执行顺序**：`S2.1 → (S2.2 + S2.4 + S2.5 并行) → S2.3 → S2.6`

> **S4 追加**：通过 OpenOCD GDB server（RDP）填充数据访问与断点能力；执行控制继续走 telnet 命令通道。

### 4.3 GDB-RSP 最小子集（S4）

当前实现 packet：`g`（读寄存器）· `P`（写单寄存器）· `m/M`（读/写内存）· `Z0/Z1/Z2/Z3` + `z0/z1/z2/z3`（断点/读写监视点）。解析用 `+`/`$.../#` 帧格式，负确认时重发一次。`?`、`G`、`s`、`c`、`qSupported` 尚未实现。

寄存器名集：Cortex-M 用静态目标表；其余架构经 `qXfer:features:read` 拉取 target description 反查名称，填入 `RegisterBank.arch`。

### 4.4 验收

- telnet 侧：MockOpenOCD 返回 golden 输出，`executeCommand` 解析全部通过。
- RDP 侧（S4）：Mock 已覆盖客户端当前实现的 `connect → 读写寄存器/内存 → 设置/清除断点`，相关 Debug 测试目标已构建且 CTest 6/6 通过。执行控制由 S3 telnet 通道覆盖；真实硬件仍待设备验收。

---

## 5. M2 烧写模块 Flash

**阶段**：S7（延期）· **依赖**：M1(M8) · **测试**：MockOpenOCD telnet

### 5.1 接口清单

```cpp
namespace sixer::flash {

struct FlashOptions {
    std::string imagePath;      // .elf / .hex / .bin
    uint64_t baseAddr = 0;      // bin 必填
    bool eraseFirst = true;
    bool verify = true;
    bool resetAfter = true;
    std::chrono::milliseconds eraseTimeout{30000}; // 防超大扇区误判
};

struct FlashProgress {
    size_t sector = 0, totalSectors = 0;
    size_t bytes = 0, totalBytes = 0;
    std::string phase;          // "erase" | "write" | "verify"
};

struct FlashInfo {
    struct Bank { uint64_t base; size_t size; size_t sectorSize; size_t sectorCount; };
    std::vector<Bank> banks;
};

// ---- 烧写后端抽象（留缝）----
// 未来 bootloader/DFU/UART-IAP 等不经过调试器的烧写方式，只实现本接口，
// 不触碰 DAL 与 DebugSession。首实现为基于 OpenOCD 的 OpenOcdFlashDriver。
class IFlashDriver {
public:
    virtual ~IFlashDriver() = default;
    virtual Result<FlashInfo> getFlashInfo() = 0;
    virtual Result<> program(const FlashOptions& opt,
                             std::function<void(const FlashProgress&)> onProgress) = 0;
    virtual Result<> verify(const FlashOptions& opt) = 0;
    virtual void cancel() = 0;                // 扇区边界生效
};

class OpenOcdFlashDriver final : public IFlashDriver { /* 走 dal::DeviceController 命令通道 */ };

class FlashController {
public:
    explicit FlashController(std::unique_ptr<IFlashDriver> programmer);
    void program(const FlashOptions& opt);   // 异步。进度→"flash.progress"，结果→"flash.done"/"flash.failed"
    void cancel();                            // 幂等；扇区边界生效，绝不在擦除中途断线
    Result<> verify(const std::string& imagePath);          // 同步校验
    Result<FlashInfo> getFlashInfo();         // 缓存扇区表
};

} // namespace sixer::flash
```

### 5.2 事件契约

| 主题 | 载荷 |
|---|---|
| `flash.progress` | `FlashProgress` |
| `flash.done` | `{bytes, elapsedMs}` |
| `flash.failed` | `Error`（典型 `-3001/-3002/-3003/-3004`） |

### 5.3 实现子步骤

1. `FlashInfo` + `getFlashInfo`（`flash info` 解析 → 缓存扇区表）。
2. `program` 单命令路径：`program <img> verify reset exit`（Flash 阶段实施，见路线图 S7）。
3. `verify` / `cancel`。
4. 后续升级：改 `flash write_image <img> <addr> erase` + `verify_image`，逐扇区上报进度。

### 5.4 并发规则

`program()` 期间持有 `DeviceController::acquireExclusive`；调试/trace RPC 返回 `-2003 调试口忙`。

### 5.5 验收

Mock 上模拟擦除/写入/校验全流程（含注入失败、cancel 中断）；真实 ST-Link 完成一次下载。

---

## 6. M5 服务层

**阶段**：S4（最小 stdio/NDJSON RPC）→ S5（完整 JsonRpcServer）→ S6（MCP）· **依赖**：M2/M3/M4/M7 的 API（stub 可先跑）· **测试**：无硬件端到端

当前已提供 `sixer_rpc`，通过标准输入输出承载 JSON-RPC 2.0，每行一个请求和响应，
用于无 UI 的变量调试闭环。已实现 `target.attach/detach/status/halt/run/step`、
`debug.variables`、`watch.add/remove/refresh`；完整网络服务仍按下述步骤实现。

### 6.1 接口清单

```cpp
namespace sixer::server {

struct ServiceConfig {
    uint16_t port = 0;                  // 0 = 随机端口
    bool enableWebSocket = true;
    std::string tokenFile;              // 默认 ~/.sixer/token（0600）
    size_t maxConcurrentRpc = 32;
};

// JSON-RPC 2.0：TCP(JSON Lines) + WebSocket
class JsonRpcServer {
public:
    Result<> start(const ServiceConfig&);
    Result<> stop();
    uint16_t actualPort() const;
    std::string token() const;

    // 业务方法注册："flash.program" → handler；handler 抛/返回非 Result 视为内部错误 -6001
    void registerMethod(std::string name,
                        std::function<Result<json>(const json& params)> handler);
    // 事件广播：推给订阅了该主题的连接
    void notify(const std::string& topic, const json& params);
    // 鉴权钩子（默认 Bearer token 校验）
    void setAuth(std::function<bool(const json& req, std::string* err)> auth);
    // 订阅管理：客户端发 "rpc.subscribe" {topics:[...]} / "rpc.unsubscribe"
};

} // namespace sixer::server
```

### 6.2 服务层聚合器（注册全部业务方法）

```cpp
// 把 M2/M3/M4/M7 的模块 API 映射为 RPC 方法。这是全项目唯一的"业务→服务"映射点。
namespace sixer::server {
class ApiRouter {
public:
    ApiRouter(flash::FlashController&, debug::DebugSession&,
              trace::TraceController&, profiler::Sampler&,
              project::ProjectManager&, dal::DeviceController&);
    void registerAll(JsonRpcServer& srv);   // 见 DEVELOPMENT.md §7.2 方法表
};
}
```

### 6.3 McpAdapter（薄桥，独立进程）

- 实现：Python 官方 MCP SDK；stdio + Streamable HTTP 双传输。
- 契约：`mcp/tools.yaml`（或等价结构）声明 tool → RPC 方法映射 + approval 级别 + 描述。
- 配置示例（Claude Code / Codex）进 `examples/`，含权限矩阵（见 DEVELOPMENT.md §7.4）。

### 6.4 实现子步骤

1. `sixer_rpc`（已完成最小范围）：stdio/NDJSON、变量调试方法和 attach/session 生命周期。
2. `JsonRpcServer`：asio 上跑 TCP JSON Lines + WebSocket、`registerMethod`、`notify`、token 鉴权。
3. `ApiRouter`：**注册 DEVELOPMENT.md §7.2 全部方法，未实现模块返回 `-6002`**。
4. 事件桥：EventBus 各主题 → `notify` 转发。
5. McpAdapter 薄桥 + 两份客户端配置示例。

### 6.5 验收

无硬件：`sixer-cli system.ping` 通；Mock 上 `flash.program` 走通；Claude Code 内调用 `read_memory`/`flash_program`（审批弹窗）全流程成功。

---

## 7. M3 调试模块 Debug

**阶段**：S4–S6（分批）· **依赖**：M1(GDB-RSP)、M8、disasm 子模块、dwarf 子模块（S7）· **测试**：`DebugSession` 基础代码、最小 GDB-RSP mock 与集成测试已加入；Debug 测试目标已构建且 CTest 6/6 通过

当前 `DebugSession` 已实现 attach/detach、run/halt/step-into、寄存器与内存读写、断点增删/启停/枚举及目标事件状态更新。step-over/out 返回 `-6002`；反汇编、DWARF 源码定位与函数符号查询尚未实现。真实硬件验收尚未进行。

`VariableMonitor` 已支持从 ELF 加载全局变量、列出变量、watch/unwatch，由调用方通过 `refresh()` 按需读取当前值，也支持后台固定周期刷新并通过回调推送快照。`sixer_rpc` 已将该能力以及 target 生命周期暴露为 stdio/NDJSON RPC；本机浏览器 UI 已提供变量展示，完整网络服务和真实硬件联调尚未实现。

### 7.1 接口清单

```cpp
namespace sixer::debug {

enum class StepMode { Into, Over, OutOf };
enum class BreakpointKind { Software, Hardware, ReadWatch, WriteWatch };
using BreakpointId = std::string;      // "bp-1"
struct Breakpoint { BreakpointId id; uint64_t addr; BreakpointKind kind; bool enabled; uint32_t hitCount; };
struct SourceLocation { std::string file; int line; bool valid = false; };
struct Symbol { uint64_t addr; uint64_t size; std::string name; };

enum class SessionState { Detached, Connecting, Running, Halted, Stepping, Error };

class DebugSession {
public:
    // 生命周期
    Result<> attach(const dal::TargetConfig&);   // 连接 DAL + 装载符号表
    Result<> detach();
    SessionState state() const;
    uint64_t pc() const;

    // 执行控制
    Result<> run();  Result<> halt();  Result<> step(StepMode m);

    // 寄存器/内存（透传 DAL + 附加一致性校验）
    Result<dal::RegisterBank> readRegisters();
    Result<> writeRegister(std::string_view name, uint64_t v);
    Result<std::vector<uint8_t>> readMemory(uint64_t addr, size_t len);
    Result<> writeMemory(uint64_t addr, const std::vector<uint8_t>& data);

    // 断点
    Result<BreakpointId> addBreakpoint(uint64_t addr, BreakpointKind kind = BreakpointKind::Software);
    Result<> removeBreakpoint(BreakpointId id);
    Result<std::vector<Breakpoint>> listBreakpoints();
    Result<> setBreakpointEnabled(BreakpointId id, bool enabled);

    // 视图
    Result<std::vector<disasm::Instr>> disassemble(uint64_t addr, size_t count);
    Result<SourceLocation> resolveLine(uint64_t addr);      // dwarf
    Result<Symbol> functionAt(uint64_t addr);               // dwarf

    // 事件："debug.stateChanged" {state, pc}
};

} // namespace sixer::debug
```

### 7.2 反汇编子模块 disasm

```cpp
namespace sixer::disasm {
struct Instr {
    uint64_t addr; uint32_t size;
    std::string mnemonic; std::string opStr;
    bool isBranch; bool thumb;
    std::string targetSymbol;   // 分支目标可解析时
};
class Disassembler {
public:
    Disassembler();   // Capstone arm/thumb 双模式初始化
    Result<std::vector<Instr>> disassemble(const uint8_t* code, size_t len,
                                          uint64_t baseAddr, bool thumb);
};
}
```

### 7.3 源码级子模块 dwarf（S7 实现）

```cpp
namespace sixer::dwarf {
// 轻量实现：只解析 .debug_line（地址↔行号）与函数符号表
class DwarfParser {
public:
    static Result<std::unique_ptr<DwarfParser>> load(const std::string& elfPath);
    Result<debug::SourceLocation> resolveLine(uint64_t addr);  // 行表二分
    Result<debug::Symbol> functionAt(uint64_t addr);
    Result<std::vector<debug::Symbol>> functions();
};
}
```

### 7.4 实现子步骤

1. `DebugSession` 基础状态机 + 执行控制（透传 DAL）已加入；Mock/CTest 已通过，真实硬件待验收。
2. 断点增删、启停与枚举已加入；`hitCount` 统计尚未实现。
3. disasm：Capstone 封装 + Thumb-2 自动切换。
4. **S7** dwarf 轻量解析 → `resolveLine` / `functionAt`。

### 7.5 验收

Mock RDP：`attach → run → breakpoint 命中 → halt → 读寄存器/内存 → disassemble → step` 全链；S7 后 `resolveLine` 返回正确 `{file, line}`。

---

## 8. M4 性能分析 Trace / Sampler

**阶段**：S7（Trace）、S6（Sampler，与调试核心同时）· **依赖**：M1(M8) · **测试**：Mock 注入 trace 流

### 8.1 TraceController 接口

```cpp
namespace sixer::trace {

struct TraceConfig {
    uint32_t swoFreq;            // 必须与目标 TPIU 配置一致
    uint16_t portMask = 0x0003;  // bit0=printf, bit1..15=用户事件
    uint32_t bufferedMs = 100;   // 事件缓冲窗口
};

struct TracePacket {
    uint64_t ts;                 // tick（TPIU 同步包对齐）
    uint8_t port;                // 0=printf, 1-31=用户
    std::vector<uint8_t> payload;
};

// ---- trace 源抽象（留缝）----
// SWO/ITM 是首实现；ETM、RISC-V trace、JLink RTT 各自实现本接口并归一化为 TracePacket。
class ITraceSource {
public:
    virtual ~ITraceSource() = default;
    virtual Result<> start(const TraceConfig&) = 0;
    virtual Result<> stop() = 0;
    virtual bool isRunning() const = 0;
    virtual Result<std::vector<TracePacket>> read(uint32_t maxCount) = 0; // 增量读取
    virtual Result<uint64_t> lostCount() = 0;
};

class SwoItmSource final : public ITraceSource { /* 经 dal 收 SWO 流，独立读线程解析 ITM 包 */ };

class TraceController {
public:
    explicit TraceController(std::unique_ptr<ITraceSource> src);
    Result<> start(const TraceConfig&);
    Result<> stop();
    bool isRunning() const;
    Result<std::vector<TracePacket>> dump(uint32_t maxCount);  // 委托 src.read
    Result<uint64_t> lostCount();                             // 溢出统计(-4002)
    // 流式：EventBus<TracePacket> 批量订阅（攒批 + 环形缓冲），见 PERFORMANCE.md §2.1
};
}
```

### 8.2 Sampler 接口

```cpp
namespace sixer::profiler {

struct ProfileConfig {
    std::chrono::microseconds period{1000};   // 采样周期（DWT 校准）
    bool includeIdle = true;                  // 空转时继续采，统计空闲占比
    std::chrono::seconds maxDuration{0};      // 0 = 手动 stop
};

struct Frame { std::string name; double self; double total; std::vector<Frame> children; };
struct ProfileData { size_t sampleCount; std::vector<Frame> trees; };

class Sampler {
public:
    Result<> start(const ProfileConfig&);
    Result<> stop();
    bool isRunning() const;
    Result<ProfileData> snapshot();   // 火焰图 JSON（见 DEVELOPMENT.md §8.3）
    Result<size_t> dropCount();       // 因 halt 失败丢弃的样本
};
}
```

### 8.3 实现子步骤

1. Sampler：独立线程，周期 `halt → 读 PC → resume`；DWT 校准采样周期；地址直方图。
2. Trace：DAL 收 SWO 流 → 独立读线程解析 ITM 包 → 事件流 + 缓冲。
3. 输出：`ProfileData` 直接可渲染 Speedscope / 火焰图 SVG（渲染在客户端）。

### 8.4 验收

Sampler：Mock 目标跑循环时快照统计 CPU 占比合理、`dropCount` 可观测。
Trace：注入 ITM 包流，`dump` 按端口/时间戳正确还原；溢出触发 `trace.overflow`。

---

## 9. M7 工程模型与工具链

**阶段**：S2（最小子集）→ S8（完整）· **依赖**：M8、M1 的 `TargetConfig` 类型

### 9.1 接口清单

```cpp
namespace sixer::project {

// 与 DEVELOPMENT.md §6.7 的 JSON schema 1:1
struct ProjectFile {
    int schemaVersion;
    std::string name;
    struct Target { std::string mcu; std::string flashBank; } target;
    struct Toolchain { std::string compiler; std::string objcopy; } toolchain;
    struct Image { std::string elf, hex, bin; } image;
    struct OpenOcd { std::vector<std::string> config; uint32_t adapter_speed_hz; } openocd;
    struct Trace { uint32_t swoFreq; std::vector<int> ports; } trace;
    nlohmann::json extra;         // 未知字段保留，向前兼容
};

class ProjectManager {
public:
    Result<ProjectFile> load(const std::string& path);       // 解析 + schema 校验
    Result<> save(const ProjectFile&, const std::string& path);
    Result<> validate(const std::string& path);             // 只校验
    Result<dal::TargetConfig> toTargetConfig(const ProjectFile&);  // 工程 → DAL 配置
};
}

namespace sixer::toolchain {
struct ToolchainInfo { std::string gcc; std::string objcopy; std::string version; };
class ToolchainDetector {
public:
    Result<ToolchainInfo> detect();   // PATH 探测 + 版本校验（S8）
};
}
```

### 9.2 实现子步骤

1. S2：`ProjectFile` 数据类型 + `toTargetConfig`（从 CLI 参数/简易 JSON 生成配置）。
2. S8：`ProjectManager` 完整 load/save/validate + schema 校验器；`ToolchainDetector`。

### 9.3 验收

`validate` 拒绝非法字段（错误码 `-5002`）；`toTargetConfig` 正确展开默认端口/参数。

---

## 10. M6 GUI（Phase 4）

**阶段**：S8 · **依赖**：M5 服务 · **纪律**：只连 JSON-RPC，零核心耦合

### 10.1 需要实现的窗口与对应 RPC

| 窗口 | RPC 依赖 | 实现要点 |
|---|---|---|
| 工程树 | `project.load` / `save` | 加载 `.sixer.json`，显示源文件/镜像 |
| 连接/烧写栏 | `target.connect`、`flash.program` | 进度条订阅 `flash.progress` |
| 编辑/反汇编区 | QScintilla + `disasm.range` | 源码/反汇编双栏，同步高亮 |
| 寄存器窗口 | `reg.read`（周期刷新 on halt） | `RegisterBank` 表格，双击可写 |
| 内存窗口 | `mem.read` | 地址导航 + 十六进制/ASCII |
| Watch | `mem.read`（表达式→地址） | 简单表达式监视 |
| 断点栏 | `bp.list` / `add` / `remove` | 命中计数显示 |
| Trace 面板 | `trace.subscribe` / `dump` | printf 滚动 + 事件时间线 |
| Profile 面板 | `profile.start` / `snapshot` | 火焰图 / 表格 |

### 10.2 实现子步骤

1. Qt 工程壳 + 服务连接管理（token/端口）。
2. 连接 + Debug 控制栏（第一个可演示 GUI 里程碑）；烧写栏在 S7 接入。
3. 调试三窗（寄存器/内存/断点）+ 反汇编。
4. Trace/Profile 面板。

当前已交付本机浏览器 Debug 工作台 `src/gui/`：Node.js 仅监听 loopback，启动
`sixer_rpc` 并将 HTTP 请求转为 stdio JSON-RPC。已有连接配置、run/halt/step、
ELF 全局变量监视与定时刷新、寄存器读写、内存读取、断点管理。OpenOCD 和 ELF
路径支持 Windows 原生文件选择器，也可继续手动输入；取消选择不会改写当前输入，
选定路径会写入浏览器本地设置。Qt 桌面客户端、
源码编辑、Trace/Profile 与烧写界面仍按上述步骤后续实现。

---

## 11. 模块间契约（EventBus 主题 + 依赖矩阵）

### 11.1 EventBus 主题表（生产者 → 消费者）

| 主题 | 生产者 | 消费者 | 载荷 |
|---|---|---|---|
| `dal.event` | DeviceController | DebugSession、服务层 | `TargetEvent` |
| `debug.stateChanged` | DebugSession | 服务层、GUI | `{state, pc}` |
| `flash.progress` | FlashController | 服务层、GUI | `FlashProgress` |
| `flash.done` / `flash.failed` | FlashController | 服务层、GUI | 结果 / `Error` |
| `trace.packet` | TraceController | 服务层、GUI | `TracePacket` |
| `trace.overflow` | TraceController | 服务层、GUI | `{lost}` |
| `profiler.done` | Sampler | 服务层、GUI | `ProfileData` |
| `target.probeLost` | DeviceController | 服务层 | `{}` |

> 服务层把上述主题统一转发为 JSON-RPC `notify`；客户端可订阅任意子集。
>
> **载荷约定（F5）**：所有事件载荷顶层携带 `sessionId`；多核/多目标时再加 `domainId`。
> 现在不加实现，仅约定字段存在性——将来加维度是加字段，而非改结构。
>
> **载荷类型（性能）**：事件载荷为类型化 C++ 值（`EventBus<Payload>`），JSON 序列化仅在 RPC 边界发生，见 PERFORMANCE.md §2.1。

### 11.2 依赖矩阵

| 模块 | 依赖 | 被依赖方 | 不允许 |
|---|---|---|---|
| M8 | 无 | 全部 | — |
| M1 | M8 | M2/M3/M4/M7 | 业务逻辑 |
| M2 | M1 | M5 | 直连 OpenOCD |
| M3 | M1、M8、disasm、dwarf | M5 | 直连 OpenOCD |
| M4 | M1 | M5 | 阻塞主循环 |
| M5 | M2/M3/M4/M7 | M6、MCP | 设备逻辑 |
| M6 | M5 | — | include 核心内部头文件 |
| M7 | M8、M1(类型) | M5、M6 | 设备访问 |

---

## 12. 实现顺序检查表

> 作为开发看板使用：每完成一项打勾。勾完 S1–S7 即达到"AI 可用的完整服务"。

- [ ] **S1** 基础设施：`Error/Result` · `SIXER_LOG` · `EventBus` · `ThreadPool/Strand`
- [ ] **S2** DAL + M7 最小子集（详见 §4.2）：
  - [ ] S2.1 数据类型 + `TelnetOutputParser` + golden 样本
  - [ ] S2.2 `OpenOcdProcess`：进程拉起/探活/崩溃检测
  - [ ] S2.3 `OpenOcdAdapter` telnet 通道 + `DeviceController` 门面（执行控制可用）
  - [ ] S2.4 M7 最小子集：`ProjectFile` + `ToTargetConfig()`
  - [ ] S2.5 MockOpenOCD telnet 端
  - [ ] S2.6 集成测试：全链路连通
- [x] **S3** Debug 执行控制：telnet 命令已接入；Mock 流程 CTest 已通过（连接 · halt/resume/step · soft/hard reset），真实硬件待验收
- [x] **S4** Debug 数据面：GDB-RSP 客户端、最小 RDP mock/集成测试及 `DebugSession` 基础实现已加入；Debug 测试 CTest 6/6 通过，step-over/out、反汇编及符号定位尚未实现
- [x] **S5（最小范围）**：`sixer_rpc` stdio/NDJSON RPC 与变量监视 API 已实现
- [ ] **S5（完整范围）**：`JsonRpcServer` TCP/WebSocket · 鉴权 · 事件桥 · 完整 Debug API
- [ ] **S6** MCP 与调试增强：`McpAdapter` · Capstone 反汇编 · `Sampler`
- [ ] **S7** 延后能力：Flash 烧写 · SWO/ITM Trace · 源码级符号定位
- [x] **S8（Debug 浏览器工作台）**：本机连接、实时变量监视、寄存器、内存、断点
- [ ] **S8（完整范围）**：`ProjectManager` 校验 · `ToolchainDetector` · Qt 工作台

---

**✅ PASS-1** — 接口契约按 Debug 优先排序；Flash 标记延期。S3 Mock 流程与 S4 Debug 测试目标已构建，CTest 6/6 通过；真实硬件待设备验收。`DebugSession` 尚不支持 step-over/out、反汇编和符号定位。`VariableMonitor` 支持 ELF 全局变量、watch/unwatch、调用方主动 `refresh()`，以及后台固定周期刷新和回调推送；`sixer_rpc` 已提供 stdio/NDJSON RPC（target、变量、寄存器、内存、断点）。本机浏览器工作台已提供上述 Debug 操作界面；Qt 桌面客户端、TCP/WebSocket、鉴权、事件推送及其他业务 API 尚未实现。当前 GDB-RSP 实现仅支持 Windows socket，寄存器定义固定为 Cortex-M；其他平台与架构需后续扩展。数据面在 telnet 连接后首次请求时才连接配置的 GDB 端口。已知会随实测调整的点：`Result` 是否替换为 `tl::expected`（触发条件见 DEVELOPMENT.md §11.1）。
