# MCP 知识（M5 AI 集成）

## 0. 如果你不熟悉：AI 怎么操作硬件？

Claude Code 或 Codex 是一个 AI 编程代理——它能读代码、写代码，但它**不能直接操作硬件**。它需要一套"工具"来烧写芯片、读内存、设断点。

**MCP（Model Context Protocol）**就是 AI 代理调用外部工具的标准协议。你可以理解为"AI 世界的 JSON-RPC"。Sixer 的 McpAdapter 就是一个翻译层——把 AI 的 MCP 调用翻译成 Sixer 核心的 JSON-RPC 方法。

```
Claude Code ──MCP──► McpAdapter ──JSON-RPC──► sixer-core ──telnet──► OpenOCD ──SWD──► 芯片
```

> ⚠️ MCP 规范在 2026 年处于大改期。以下内容以当前规范为准，具体以官方文档为准。

---

## 1. 核心概念

| 概念 | 说明 | Sixer 对应 |
|---|---|---|
| **Tools**（工具） | AI 可执行的**操作**：烧写、读内存、设断点 | `flash_program`、`read_memory`、`set_breakpoint` |
| **Resources**（资源） | AI 可**读取**的数据：目标信息、工程文件 | 芯片型号、工程配置、trace 快照 |
| **Prompts**（提示模板） | 可复用的提示词 | 可选，首版不实现 |

### 工具调用的生命周期

```
1. AI 看到 tools/list：知道有哪些工具可用
2. AI 决定"我需要烧写" → tools/call("flash_program", {image: "app.elf"})
3. McpAdapter 转发 → JSON-RPC flash.program → sixer-core
4. 烧写完毕 → 结果逐层返回
```

---

## 2. 传输方式

| 方式 | 说明 | 适用场景 |
|---|---|---|
| **stdio** | McpAdapter 作为子进程启动，JSON-RPC 走 stdin/stdout | 本地使用，最简单 |
| **Streamable HTTP** | McpAdapter 是 HTTP 服务，`POST /mcp` 交换 JSON-RPC | 远程/IDE 插件 |

首版两种都要支持。

---

## 3. 2026 年协议变更（⚠️ 注意）

| 变更 | 说明 |
|---|---|
| 移除 `initialize` 握手 | 改为无状态模型，协议版本每请求带 |
| `server/discover` | 新增：发现可用的 MCP server |
| MRTR | Multi Round-Trip Request：多轮响应取代 server 主动调用 |
| `roots`/`sampling`/`logging` 废弃 | 12 个月过渡期后移除 |

**对 Sixer 的意义**：正因为规范在动，McpAdapter 必须基于**官方 SDK**（Python 或 TypeScript 版本）构建，让 SDK 跟着规范更新。C++ 核心只承诺 JSON-RPC 契约，不跟 MCP 规范变更。这是 Sixer 架构的核心决策。

---

## 4. 安全模型

三层防护：

| 层级 | 机制 |
|---|---|
| **传输级** | Bearer token 鉴权——不知道 token 发不了请求 |
| **工具级** | Host 侧审批——Claude Code 每次危险操作弹窗确认 |
| **审计级** | Server 记录"谁、何时、调了哪个工具、参数是什么" |

危险操作（`flash_program`：会擦除芯片、`target_reset`：会复位目标）标记为"需确认"。只读操作（`read_memory`、`read_registers`）可设为自动通过。

---

## 5. McpAdapter 设计

```
MCP Host (Claude/Codex) ◄──MCP──► McpAdapter (Python, 官方 SDK) ◄──JSON-RPC──► sixer-core
```

- **职责**：`tools/list` ↔ RPC 方法列表的一对一映射 + 描述注入 + 结果转换
- **工具描述是关键**：AI 根据 `description` 字段判断"什么时候该用这个工具、有什么副作用"。烧写工具的描述必须写明"会擦除目标 Flash"
- **日志走 stderr**：McpAdapter 的日志只能走 stderr 或文件。stdin/stdout 是 MCP 协议通道，不能污染
- **token 通过环境变量传递**：`SIXER_TOKEN`，不硬编码在配置里

---

## 6. 客户端配置示例

### Claude Code

```json
// ~/.claude.json 或项目 .mcp.json
{
  "mcpServers": {
    "sixer": {
      "command": "python",
      "args": ["mcp/server.py"],
      "env": {"SIXER_TOKEN": "${SIXER_TOKEN}"}
    }
  }
}
```

### Codex

```toml
# ~/.codex/config.toml
[mcp_servers.sixer]
command = "python"
args = ["mcp/server.py"]

[mcp_servers.sixer.tools.flash_program]
approval_mode = "approve"     # 危险操作强制人工确认

[mcp_servers.sixer.tools.read_memory]
approval_mode = "auto"        # 只读操作自动通过
```

---

## 7. 常见坑

1. **不要手写 MCP 协议层**：规范 2026 年多次破坏性变更，手写必亡。永远跟官方 SDK。
2. **工具描述决定 AI 行为**：危险操作的描述含糊 → AI 误用。必须写明副作用和前置条件。
3. **stdio 退出清资源**：McpAdapter 进程退出时释放 OpenOCD 连接——这是 Host 启停 server 的正常流程。
4. **stdout 只走协议数据**：任何日志走 stderr 或文件，否则 MCP 协议解析出错。
5. **超时**：Codex 默认 `tool_timeout_sec = 60s`。烧写大固件可能超时——长操作要报进度。

## 8. 权威出处

- MCP 规范：https://modelcontextprotocol.io
- Claude Code MCP 文档：Anthropic 官方文档
- Codex MCP 文档：https://developers.openai.com/codex/mcp
- 官方 SDK：modelcontextprotocol/python-sdk、modelcontextprotocol/typescript-sdk
