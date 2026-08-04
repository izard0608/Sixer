# Sixer 知识文档

> 面向**用过 STM32CubeMX + CLion + Keil 开发机器人项目**的读者。你熟悉 C++17、用过 FreeRTOS、知道怎么用 Keil 下载和调试——但不熟悉 Cortex-M 内部原理、GDB、OpenOCD，也没用过 spdlog/nlohmann/vcpkg 等 C++ 生态库。每篇文档从你已有的知识出发，解释一个领域概念。

## 文件导航

| 知识文档 | 一句话 | 读它的时机 |
|---|---|---|
| [openocd.md](openocd.md) | OpenOCD ≈ "Keil 调试驱动的开源替代"：怎么启动、telnet 命令、进程管理 | P0：写 DAL 之前 |
| [gdb-remote-protocol.md](gdb-remote-protocol.md) | 调试器和芯片之间的"对话语言"（RDP）：帧格式、命令、断点 | P2：做 Debug 模块之前 |
| [cortex-m.md](cortex-m.md) | 你用的 STM32 芯片内部的调试硬件：寄存器、CoreSight、FPB/DWT/ITM | P0–P3：理解硬件能力 |
| [perf-analysis.md](perf-analysis.md) | 怎么测量程序性能：硬件 SWO trace 和软件采样 Profiler | P3：做 Trace 模块之前 |
| [elf-dwarf.md](elf-dwarf.md) | .elf 文件内部长什么样、怎么从地址反查源码行号 | P2：做反汇编/源码定位之前 |
| [flash.md](flash.md) | Keil "Download" 按钮背后的物理过程：Flash 为什么先擦后写、为什么慢 | P0：做烧写模块之前 |
| [json-rpc.md](json-rpc.md) | Sixer 服务的通信协议：请求/响应/推送 | P1：做服务层之前 |
| [mcp.md](mcp.md) | AI 代理怎么调用硬件工具的协议（你没搭过的 MCP Server） | P1：做 MCP 适配层之前 |
| [gui-workbench.md](gui-workbench.md) | 自绘工作台的面板布局、渲染选型、C++ GUI 的线程安全约束 | P4：做 GUI 之前 |

## 你的起点和每篇文档的桥接

| 你已有的知识 | 本目录帮你理解 |
|---|---|
| Keil "Download" 按钮 | → Flash 物理过程、OpenOCD 的 `program` 命令 |
| Keil 调试界面（寄存器窗口、断点） | → GDB Remote Protocol 怎么实现这些操作 |
| STM32CubeMX 的芯片配置 | → Cortex-M 调试组件（CoreSight）的硬件细节 |
| .elf 文件是编译产物 | → ELF 内部结构、DWARF 调试信息、地址→行号映射 |
| FreeRTOS 任务/队列/信号量 | → C++ std::thread/mutex/condition_variable（见 util/README.md §5） |
| STM32CubeMX 的固件包管理 | → vcpkg manifest 模式管理 C++ 库依赖 |

## 阅读顺序建议

```
1. cortex-m.md     ← 从"你用的 STM32"切入，讲内部调试硬件
2. openocd.md      ← 把 Keil 调试驱动换成 OpenOCD
3. flash.md        ← "Download"按钮背后的物理过程
4. gdb-remote-protocol.md ← 调试器和芯片怎么对话
5. elf-dwarf.md    ← .elf 文件解剖
6. perf-analysis.md ← 性能测量（你之前只能用 Keil 的简单 profiler）
7. json-rpc.md     ← 服务通信协议（类似你熟悉的 API 设计）
8. mcp.md          ← AI 操作硬件（新概念，从零讲）
9. gui-workbench.md ← C++ GUI（你有其他语言经验所以主要讲差异）
```

## 约定

- 术语首次出现时给一句话定义——即使你用过 STM32，SWD/JTAG、FPB、DWT 等调试专用术语也会解释。
- 类比优先：新概念尽量和你已知的 Keil/CubeMX/FreeRTOS 概念桥接。
- 权威出处列在每篇末尾——需要精确字节级细节时去查原文。
