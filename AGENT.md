# AGENT.md — Sixer 代理指南

> 面向在 Sixer 仓库工作的 AI 代理（Claude Code 等）的持久指南。
> **开始改动前先读本文档与[文档地图](#4-文档地图)。**

---

## 1. 项目定位

**Sixer**：基于 OpenOCD 的嵌入式「烧写 + 调试 + 性能分析」一体化平台。

**终局原理（勿违背）**：这是一个 **headless 设备控制服务**，GUI 只是客户端之一；
Claude Code / Codex 通过 MCP 消费同样的能力。硬件能力全部收敛为结构化 JSON-RPC 服务。

---

## 2. 不可推翻的决策（Decision Records）

1. **Headless 服务优先**：一切能力走 JSON-RPC；GUI/CLI/AI 平等。 → DEVELOPMENT.md §1.1
2. **语言基线 C++20**；C++23 仅按触发条件（`std::expected` 确需 / CI 全量编译 / 实测收益）。 → DEVELOPMENT.md §11.1
3. **依赖 vcpkg manifest 锁定**（可换 Conan，契约是"manifest + CMake 单入口"）。
4. **MCP 用薄桥**（官方 Python/TS SDK），C++ 核心只承诺 JSON-RPC；**禁手写 MCP 协议层**。 → DEVELOPMENT.md §3.2
5. **双通道桥接**：telnet(4444) 批量命令 + GDB-RDP(3333) 精细调试。 → DEVELOPMENT.md §4.1
6. **接口先行、stub 后填**：服务 API 面 P1 冻结，未实现模块返回 `-6002`。 → IMPLEMENTATION.md §1.3
7. **寄存器模型架构无关、按名称访问**（`RegBank`=命名列表 + `ArchInfo`）。 → IMPLEMENTATION.md §4.1
8. **事件 typed 化**（`EventBus<Payload>`），JSON 只在 RPC 边界序列化。 → IMPLEMENTATION.md §3.1 / PERFORMANCE.md §2.1
9. **错误用 `Result<T>`**；禁止异常作控制流、无 RTTI；编译层 `-fno-exceptions -fno-rtti`。 → FRAMEWORK.md §2
10. **端口-适配器缝**：`IProgrammer` / `ITraceSource`；`DeviceController` 是上帝门面，仅后端 #2 出现时切片。 → FRAMEWORK.md §4
11. **OpenOCD 版本锁定**（升级 = 显式 release + golden 回归）。 → DEVELOPMENT.md §15.2

---

## 3. 架构与模块

分层：**DAL → 核心模块 → 服务层 → 客户端**，单向依赖；事件驱动（EventBus）解耦。

| 模块 | 职责 | 主导模式 | 文档 |
|---|---|---|---|
| M1 DAL | OpenOCD 唯一接触点（telnet+RDP） | 端口/适配器 + 门面 | IMPLEMENTATION.md §4 |
| M2 Flash | 烧写（擦/写/校验/取消） | 策略（IProgrammer）+ 状态 | §5 |
| M3 Debug | 执行控制/断点/反汇编/源码级 | 门面 + 状态 + 值对象 | §7 |
| M4 Trace/Profiler | SWO/ITM + 采样 | 策略（ITraceSource）+ 观察者 | §8 |
| M5 服务层 | JSON-RPC 路由 + MCP 桥 | 命令路由 + 适配器 + 组合根 | §6 |
| M6 GUI（P4） | 自绘工作台（只连 JSON-RPC） | 观察者消费端 | §10 |
| M7 工程/工具链 | 工程模型 + toolchain 探测 | 注册表 + 值对象 | §9 |
| M8 基础设施 | 错误/日志/EventBus/线程 | RAII | §3 |

---

## 4. 文档地图

| 文档 | 内容 | 何时读 |
|---|---|---|
| [DEVELOPMENT.md](docs/DEVELOPMENT.md) | 设计原理、约束（红黄蓝）、路线图 P0–P4 | 任何改动前 |
| [IMPLEMENTATION.md](docs/IMPLEMENTATION.md) | 接口契约、实现顺序 S1–S8、EventBus 主题 | 写接口/加模块前 |
| [FRAMEWORK.md](docs/FRAMEWORK.md) | 语言特性选型、设计模式、扩展点 | 理解代码组织 |
| [PERFORMANCE.md](docs/PERFORMANCE.md) | 语言层性能优化、基准约定 | 涉及热点路径 |
| [knowledge/](docs/knowledge/README.md) | OpenOCD/RDP/Cortex-M/trace/ELF-DWARF 等领域知识 | 实现对应模块时 |

---

## 5. 开发约定

### 5.1 命名（Google C++ Style）

| 类别 | 规则 | 示例 |
|---|---|---|
| 类型名（class/struct/enum/using） | PascalCase | `TargetConfig`, `EventBus`, `ResetKind` |
| 函数/方法名 | PascalCase | `Parse()`, `Get()`, `Set()` |
| 变量名（含 struct 成员） | snake_case | `openocd_args`, `core_regs`, `ptr_size` |
| 枚举值 | kPascalCase | `kConnected`, `kSoftware`, `kHalted` |
| 常量（constexpr/static const） | kPascalCase | `kErrTimeout`, `kRpcParseError` |
| 宏 | UPPER_SNAKE_CASE | `SIXER_LOGI`, `CHECK` |
| 命名空间 | snake_case（可嵌套） | `sixer::dal`, `sixer::util` |
| 文件名 | PascalCase（项目惯例） | `TargetConfig.h`, `TelnetParser.cpp` |
| class 成员变量 | snake_case + 尾后 `_` | `level_`, `dispatcher_started_` |
| struct 成员变量 | snake_case，**不加**尾后 `_` | `code`, `error_text`, `pc` |

### 5.2 Doxygen 注释规范

- **目标**：读者看完 doxygen 后即知道该实体的用途与用法，无需查阅开发文档。
- **写什么**：功能描述、前置条件、参数含义、返回值语义、使用示例（`@code`）。
- **禁止写在 doxygen**（`///`）里的内容：
  - 设计原理/架构决策（写进 IMPLEMENTATION.md / DEVELOPMENT.md）
  - 指向开发文档的引用（如 "见 §4.1"）
  - 非功能性的标签输出（如 "插件输出"、"提示词相关"）
- **写在行内注释**（`//`）里的内容：性能备注（`ponytail:`）、安全边界、已知上限、设计简化说明。

示例：
```cpp
/// @brief 按名称查找寄存器值。
/// @param name 寄存器名（如 "pc", "r0", "xpsr"）。
/// @return 找到则返回寄存器值；未知名返回 std::nullopt。
[[nodiscard]] std::optional<uint64_t> Get(std::string_view name) const {
    // ponytail: O(n) 线性搜索。寄存器数 > 200 时换 unordered_map。
    for (const auto& r : regs)
        if (r.name == name) return r.value;
    return std::nullopt;
}
```

### 5.3 其他约定

- **文件路径**：本仓库所有文件操作用**绝对 Windows 路径**（盘符 + 反斜杠，如 `E:\MyProjects\Sixer\...`）。
- **错误**：业务方法返回 `Result<T>`；禁止跨模块抛异常；异步回调禁止抛异常。
- **事件**：typed 值 + 异步广播；高频主题用批量订阅，禁逐包 JSON。
- **刻意简化**：用 `ponytail:` 注释标注（含已知上限与升级触发条件），不悄悄简化。
- **测试**：非平凡逻辑必须带自检 `demo()`/单测；解析器/EventBus 需 benchmark（PERFORMANCE.md §4）。
- **契约同步**：改接口契约 → 同步 DEVELOPMENT/IMPLEMENTATION/FRAMEWORK 三份 + 必要时 knowledge/。

### 5.4 文档写作假设（读者画像）

本项目的 `docs/knowledge/` 和 `src/core/util/README.md` 面向以下读者画像编写。
所有文档的深度、术语解释、类比选择必须对齐此假设。

| 维度 | 假设 | 对文档的要求 |
|---|---|---|
| **嵌入式工具链** | 用过 STM32CubeMX + CLion + Keil 联合开发机器人项目 | 知道什么是芯片型号/调试器/烧写；不需要解释 CubeMX 是什么。**但不知道 Keil 背后的调试协议、Flash 算法** |
| **C++** | 熟悉 C++17 及以下的非多线程常用语法（模板、RAII、move 语义、STL 容器） | 不需要解释 `std::vector`/`std::variant`/`std::function`。需要解释 C++20 新特性（如 `std::jthread`、`std::span`）和本项目用到的高级模板技巧 |
| **多线程** | 用过 RTOS（FreeRTOS 等），理解任务/信号量/互斥量的概念，但**没有用过 C++ 标准库的多线程设施** | 从 RTOS 概念桥接：`std::thread` ≈ task，`std::mutex` ≈ mutex，`std::condition_variable` ≈ task notification。需要解释 C++ 特有的 RAII 锁（`std::lock_guard`）和原子操作 |
| **Cortex-M 原理** | **不熟悉**。没用过 GDB、没用过 OpenOCD | Cortex-M 寄存器/异常/调试组件、Flash 物理特性、GDB-RDP 协议、DWARF/ELF 格式都必须从零解释。可以用 STM32 的熟悉概念（如向量表 = 中断向量表）做桥接 |
| **第三方 C++ 库** | **没用过** spdlog、nlohmann/json、Capstone、asio。**没用过** vcpkg/Conan | 每个第三方库首次出现时必须解释"它是什么、为什么用它"。vcpkg 的 manifest 模式必须解释"和 Keil 的 pack 管理有什么区别" |
| **CMake** | 只会用 IDE 自动生成的 CMakeLists.txt | 本项目手写的 CMake 语法必须加注释解释。`target_link_libraries`/`target_compile_options` 的 PUBLIC vs PRIVATE 区别要说明 |
| **MCP / AI 协议** | **没有自己搭建过** MCP server | MCP 是什么、Host/Server/Client 的角色、和 JSON-RPC 的关系都要从零解释 |
| **C++ GUI** | 没有用 C++ 写过 GUI，但用过其他语言（Python Qt / C# / Web） | 不需要解释"什么是事件循环"，但需要解释 C++ GUI 的线程安全约束（UI 线程 vs 后台线程）和渲染框架选型理由 |
| **RTOS** | 使用过，理解任务/抢占/临界区的基本概念 | 可以用 RTOS 概念做多线程的桥接。**不需要**深入 RTOS 内核实现细节 |

> **核心写作原则**：文档应该让一个"用过 STM32CubeMX+Keil 做机器人、写 C++17 裸机/RTOS 代码、没用过 GDB/OpenOCD/现代 C++ 生态库"的工程师能够独立理解 Sixer 的每个模块。

### 5.5 文档写作规范补充

- **术语首次出现必须解释**：即使读者用过 STM32，也要在第一次提到 SWD/JTAG、FPB、DWT 时给一句话定义。
- **桥接优先**：解释新概念时先找读者已知的概念做类比。例如：OpenOCD ≈ "Keil 的调试驱动但开源可脚本化"；GDB-RDP ≈ "调试器和芯片之间的串口协议"。
- **库的引入要交代动机**：不能只说"用 spdlog 做日志"——要说"spdlog 是一个 C++ 日志库，类似 Python 的 logging，我们用它而非 `printf` 是因为它可以按级别过滤、输出到文件、带时间戳和模块标签"。
- **CMake 注释从零写**：每个 `target_*` 命令都用行内注释说明它做了什么、PUBLIC/PRIVATE 的含义。

---

## 6. 工作协议

- **ABE 协议**：任何编程需求按 第0步（终局假定 + 约束编译）→ 第1轮（边界内探索 + 终局一致性评审）→ 第2轮（纠偏）执行；代码末尾附状态标记（`✅ PASS-1` / `✅ PASS-2` / `⚠️ DEGRADED` / `❌ FAILED`）。
- **最小实现（ponytail）**：先找现有/标准库方案，后最小代码；不做过度设计、不提前抽象。

---

## 7. 当前进度

- **已完成**：全部文档（四件套 + knowledge/ 10 篇）；尚未写代码。
- **下一步**：S1 — M8 基础设施（错误模型 `Result<T>`、日志、`EventBus`、线程工具），见 IMPLEMENTATION.md §12 检查表。
- 里程碑评审点：P1 末 MCP 薄桥取舍、P2 末 DWARF 自研 vs LLVM。
