# Sixer 知识文档（Knowledge Base）

> 每个模块在实现前需要掌握的**领域知识**（不含 C++ 语法本身）。
> 定位：可实施的速查级知识 + 关键协议/格式细节 + 常见坑 + 权威出处指引。

## 文件与模块对应关系

| 知识文档 | 对应模块 | 主题 |
|---|---|---|
| [openocd.md](openocd.md) | M1 DAL | OpenOCD 进程、telnet 命令、配置体系、文本解析 |
| [gdb-remote-protocol.md](gdb-remote-protocol.md) | M1/M3 | GDB Remote Serial Protocol：帧格式、命令、断点、target description |
| [cortex-m.md](cortex-m.md) | M1/M3/M4 | Cortex-M 寄存器/内存/异常/调试组件（DWT/ITM/FPB/TPIU）、Thumb-2 反汇编 |
| [perf-analysis.md](perf-analysis.md) | M4 | SWO/ITM trace 包解码、DWT 计数器、采样 Profiler、火焰图格式 |
| [elf-dwarf.md](elf-dwarf.md) | M3/M7 | ELF 结构、DWARF `.debug_line`、符号表、objcopy、arm-none-eabi 工具链 |
| [flash.md](flash.md) | M2 | NOR Flash 物理特性、擦/写/校验、扇区映射、烧写算法 |
| [json-rpc.md](json-rpc.md) | M5 | JSON-RPC 2.0、TCP/WebSocket 传输、鉴权、事件订阅 |
| [mcp.md](mcp.md) | M5 | MCP 协议、Claude Code / Codex 接入方式、2026 规范变更 |
| [qt-workbench.md](qt-workbench.md) | M6 | Qt Widgets 工作台、Dock、Model/View、QScintilla、部署 |

## 阅读建议

1. **先读与当前阶段对应的一篇**：P0 读 `openocd.md`；P1 读 `json-rpc.md` + `mcp.md`；P2 读 `gdb-remote-protocol.md` + `cortex-m.md` + `elf-dwarf.md`；P3 读 `perf-analysis.md`。
2. **按实现需求查阅**：每个文档以"直接可实施"为度，含命令示例、包格式、寄存器表、常见坑。
3. **权威出处高于本文档**：
   - OpenOCD 官方文档与源码（`src/` 下的 `--help` 也很有用）
   - GDB Remote Serial Protocol 规范（GDB 手册 Appendix）
   - ARM Cortex-M / CoreSight 官方手册（IHI0042、CoreSight Architecture Spec）
   - MCP 官方规范（modelcontextprotocol.io）
4. **版本相关**：OpenOCD 已锁定版本（见 DEVELOPMENT.md §15.2），本文档的文本解析示例以锁定版本为基准；MCP 规范处于大改期，`mcp.md` 明确标注了易变点。
