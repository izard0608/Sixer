# Sixer 知识文档

> 面向**会基础 C++、不熟悉嵌入式和硬件调试**的读者。每篇从零解释一个领域概念——先讲"是什么、为什么"，再讲协议/寄存器/命令细节。不含 C++ 语法本身（那是 util/README.md 的工作）。

## 文件导航

| 知识文档 | 一句话 | 读它的时机 |
|---|---|---|
| [openocd.md](openocd.md) | OpenOCD 是什么、怎么启动、telnet 命令怎么发 | P0：写 DAL 之前 |
| [gdb-remote-protocol.md](gdb-remote-protocol.md) | 调试器和芯片之间的"对话语言"：怎么暂停、读内存、设断点 | P2：做 Debug 模块之前 |
| [cortex-m.md](cortex-m.md) | ARM Cortex-M 芯片的内部结构：寄存器、内存布局、调试硬件 | P0–P3：理解目标芯片 |
| [perf-analysis.md](perf-analysis.md) | 怎么测量程序性能：硬件 trace（SWO）和软件采样两种方式 | P3：做 Trace 模块之前 |
| [elf-dwarf.md](elf-dwarf.md) | ELF 文件里有什么、怎么从地址反查源码行号 | P2：做反汇编/源码定位之前 |
| [flash.md](flash.md) | Flash 存储器的物理特性：为什么擦除慢、为什么要校验 | P0：做烧写模块之前 |
| [json-rpc.md](json-rpc.md) | Sixer 服务层用的通信协议：请求/响应/推送的格式 | P1：做服务层之前 |
| [mcp.md](mcp.md) | AI 代理（Claude Code/Codex）怎么调用外部工具的协议 | P1：做 MCP 适配层之前 |
| [gui-workbench.md](gui-workbench.md) | GUI 工作台的面板布局、数据刷新策略、渲染选型 | P4：做 GUI 之前 |

## 阅读顺序建议

如果你是第一次接触嵌入式调试，建议按这个顺序：

```
1. cortex-m.md     ← 先理解"目标芯片长什么样"
2. openocd.md      ← 理解"中间人"OpenOCD
3. gdb-remote-protocol.md ← 理解调试器和芯片怎么对话
4. flash.md        ← 理解烧写
5. elf-dwarf.md    ← 理解可执行文件和源码映射
6. perf-analysis.md ← 理解性能测量
7. json-rpc.md     ← 理解服务通信协议
8. mcp.md          ← 理解 AI 集成
9. gui-workbench.md ← 理解 GUI 设计
```

每个文档都从"如果你不熟悉这个概念"开始，不需要任何嵌入式或硬件背景。

## 约定

- 权威出处（ARM 手册、协议规范）在每个文档末尾列出——本文档的定位是**速查级**，不是权威参考。
- 版本相关的信息（如 MCP 2026 大改）在文档内标注 ⚠️。
- 与 Sixer 代码的直接映射关系在各模块对应文档中标注。
