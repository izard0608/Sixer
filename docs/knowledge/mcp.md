# MCP（Model Context Protocol）知识（M5 AI 集成）

MCP 是 Claude Code / Codex 等 AI 代理调用外部工具的标准协议。本项目让 AI 能直接烧写、调试、抓 profile 的核心通道。**本协议 2026 年处于大改期，以下标注 ⚠️ 的内容以官方文档为准。**

## 1. 概念

MCP 是 JSON-RPC 2.0 之上定义的一层协议，角色：

| 角色 | 说明 |
|---|---|
| **Host** | AI 代理（Claude Code、Codex）——发起方 |
| **Server** | 提供工具/资源/提示（本项目 = McpAdapter） |
| **Client** | 夹在中间的协议客户端（一般由 SDK 提供） |

三大原语：

| 原语 | 说明 | 本项目映射 |
|---|---|---|
| **Tools** | 可执行操作，需 `call_tool` | `flash_program`、`read_memory`、`set_breakpoint`… |
| **Resources** | 可读数据（文件/文档/变量） | 目标信息、工程文件、trace 快照 |
| **Prompts** | 可复用的提示模板 | 可选 |

## 2. 传输（两种都要实现）

- **stdio**：Server 作为子进程，JSON-RPC 走 stdin/stdout。本地首选，简单。
- **Streamable HTTP**（⚠️ 取代旧的 SSE 传输）：Server 是 HTTP 服务，`POST /mcp` 交换 JSON-RPC，支持长轮询/SSE 流式响应。

## 3. 协议流程（⚠️ 生命周期变更）

**旧流程（≤2025）**：
`initialize` → `notifications/initialized` → `tools/list` → `tools/call` …

**2026 大改（⚠️ 以官方为准）**：
- 移除 `initialize` 握手，改为**无状态模型**：协议版本/能力经 `_meta` 每请求携带。
- 新增 `server/discover`（发现可用 server）。
- **MRTR**（Multi Round-Trip Request）：用多个往返的响应取代 server 发起调用。
- `roots`、`sampling`、`logging` 正式废弃（有 12 个月过渡窗）。

**对项目的意义**：正因为规范在动，McpAdapter 必须基于官方 SDK（TS/Python）构建，让 SDK 跟随规范；C++ 核心只承诺 JSON-RPC 契约，不跟随 MCP 变更。这是 DEVELOPMENT.md 第一性原理第 4 条。

## 4. 工具调用（tools）

Server 声明工具 schema（`tools/list`），Host 调用（`tools/call`）。关键点：

- **工具描述**：`description` + `instructions` 是 AI 决定何时用、危险在哪的唯一依据。烧写/复位类工具描述必须写明"会擦除目标 flash / 会复位目标"。
- **结构化参数**：AI 按 JSON schema 填参，服务端再校验（双保险）。
- **结果**：返回结构化 JSON（不是文本），错误带 code/message/data 供 AI 诊断。
- **进度/长时间操作**：用 `progress` 通知（⚠️ 2026 可能变更为 MRTR 语义）。

## 5. 鉴权与权限（本项目安全模型）

| 层级 | 机制 |
|---|---|
| 传输级 | Bearer token（Streamable HTTP）；stdio 天然本地 |
| 工具级 | Host 侧审批：Codex `approval_mode` / Claude Code per-tool 审批 |
| 审计 | Server 侧记录"谁、何时、调了哪个工具、参数摘要" |

- 危险操作（flash_program、target_reset）默认"每次确认"；只读（read_memory）可 auto。见 DEVELOPMENT.md §7.4 矩阵。

## 6. 客户端配置（两份都要给出示例）

### Claude Code

```json
// ~/.claude.json 或项目 .mcp.json
{ "mcpServers": { "sixer": { "command": "python", "args": ["mcp/server.py"], "env": {} } } }
```

### Codex

```toml
# ~/.codex/config.toml
[mcp_servers.sixer]
command = "python"
args = ["mcp/server.py"]
enabled_tools = ["read_memory", "read_registers", "flash_program"]
default_tools_approval_mode = "auto"     # 只读默认
[mcp_servers.sixer.tools.flash_program]
approval_mode = "approve"                # 危险操作强制人工
```

## 7. 本项目 McpAdapter 设计

```
MCP Host (Claude/Codex) ◄─MCP─► McpAdapter (Python/TS, 官方 SDK) ◄─JSON-RPC─► sixer-core
```

- 职责：`tool schema ↔ RPC 方法` 一一映射 + 描述注入 + 结果转换。
- 传输：stdio（本地）+ Streamable HTTP（远程/IDE 插件）。
- **不实现**：无状态化/`server/discover`/MRTR 等协议机制——交给 SDK。
- 工具清单与映射维护在 `mcp/tools.yaml`（单一事实源），生成 schema 与文档。

## 8. 常见坑

1. **协议易变**：2026 规范多次破坏性变更；**不要手写 MCP 协议层**，永远跟官方 SDK。
2. **描述文本决定 AI 行为**：危险操作描述含糊 → AI 误用；写清副作用与前置条件。
3. **超时**：Host 有 `tool_timeout_sec`（Codex 默认 60s）；烧写可能超时，长操作要报进度或用异步任务。
4. **stdio 生命周期**：Host 启停 server；退出时清资源（释放 OpenOCD）。
5. **stdin/stdout 只走协议**：McpAdapter 的一切日志走 stderr/文件，否则污染协议流。
6. **token 传递**：stdio 下经 env 传递（`SIXER_TOKEN`），不硬编码在配置里。

## 9. 权威出处

- MCP 规范：https://modelcontextprotocol.io （规范、SDK 分档）
- Claude Code MCP 文档（anthropic 官方 docs）
- Codex MCP 文档：https://developers.openai.com/codex/mcp
- 官方 SDK 仓库：modelcontextprotocol/*-sdk（TS/Python）
