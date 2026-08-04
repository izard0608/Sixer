# MCP 知识（M5 AI 集成）

## 0. AI 怎么操作硬件？

Claude Code 是一个 AI 编程助手——它能读代码、写代码，但它不能直接操作 ST-Link。它需要一套"工具"来烧写芯片、设断点、读内存。

**MCP（Model Context Protocol）** = AI 代理调用外部工具的标准协议。就像你定义的 UART 通信协议让上位机控制机器人——MCP 是通用版的"上位机↔控制器"协议，只是上位机换成了 AI。

```
Claude Code ──MCP──► McpAdapter(Python) ──JSON-RPC──► sixer-core ──telnet──► OpenOCD ──SWD──► STM32
```

Sixer 的 McpAdapter 就是翻译层——把 AI 的 MCP 调用翻译成核心的 JSON-RPC 方法。你不需要手写 MCP 协议层——基于官方 SDK（Python 版本）薄封装即可。

> ⚠️ MCP 规范 2026 年大改。永远跟官方 SDK，不要自己实现协议细节。

---

## 1. 三个角色

| 角色 | 谁 | 做什么 |
|---|---|---|
| **Host** | Claude Code / Codex | AI 代理——发起工具调用（"帮我烧写这个固件"） |
| **Client** | SDK 内置 | 协议层——消息编码/解码/传输 |
| **Server** | Sixer 的 McpAdapter | 提供工具——告诉 AI 有哪些工具可用、怎么调用 |

核心概念：

| 概念 | 说明 | Sixer 对应 |
|---|---|---|
| **Tools** | AI 可执行的操作 | `flash_program`、`read_memory`、`set_breakpoint` |
| **Resources** | AI 可读取的数据 | 芯片型号、工程配置、trace 快照 |

---

## 2. 工具调用的生命周期

```
1. Host 调用 tools/list → McpAdapter 返回工具清单（名称+参数+schema+描述）
2. AI 分析用户的自然语言请求，决定"需要烧写" → 调用 tools/call("flash_program", {image:"app.elf"})
3. McpAdapter 转发 → JSON-RPC flash.program → sixer-core 执行
4. 结果逐层返回给 AI
```

关键是第 1 步的**工具描述**——AI 完全靠 `description` 字段理解"这个工具做什么、什么时候用、有什么副作用"。烧写工具的描述必须写清"会擦除芯片 Flash"。

---

## 3. 传输

| 方式 | 适用场景 |
|---|---|
| **stdio** | McpAdapter 作为子进程，JSON-RPC 走 stdin/stdout。本地最简单 |
| **Streamable HTTP** | McpAdapter 作为 HTTP 服务。远程/IDE 插件用 |

---

## 4. 安全模型

| 层 | 怎么做 |
|---|---|
| 鉴权 | Bearer token——不知道 token 发不了请求 |
| 审批 | Host 侧——Claude Code 危险操作弹窗确认（类似银行 App 转账前确认） |
| 审计 | Server 记录日志：谁、何时、调了哪个工具、参数是什么 |

`flash_program`（会擦除芯片）= 每次确认。`read_memory`（只读）= 自动通过。

---

## 5. 常见坑

1. **不要手写 MCP 协议层**：跟官方 SDK——规范大改你只需要升级 SDK。
2. **工具描述 = AI 行为的唯一参考**：描述不清 → AI 可能误用危险操作。
3. **McpAdapter 日志只走 stderr**：stdin/stdout 是 MCP 协议通道，污染即解析出错。
4. **长操作要报进度**：烧写大固件可能超过 Host 的超时（默认 60s）。

## 6. 权威出处

- MCP 规范：https://modelcontextprotocol.io
- Claude Code MCP 文档 / Codex MCP 文档
- 官方 SDK：modelcontextprotocol/python-sdk
