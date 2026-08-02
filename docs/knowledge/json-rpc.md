# JSON-RPC 与传输知识（M5 服务层）

核心服务暴露的契约是 JSON-RPC 2.0，走 TCP（JSON Lines）与 WebSocket 双传输。这里是与本实现直接相关的协议细节。

## 1. JSON-RPC 2.0 消息

### 请求
```json
{ "jsonrpc": "2.0", "id": 1, "method": "flash.program", "params": { "image": "app.elf" } }
```
- `id`：数字/字符串，请求方回显。**通知**（无需回复）省略 `id`。

### 成功响应
```json
{ "jsonrpc": "2.0", "id": 1, "result": { "ok": true } }
```

### 错误响应（统一结构）
```json
{ "jsonrpc": "2.0", "id": 1, "error": { "code": -32602, "message": "Invalid params", "data": {...} } }
```

### 标准错误码

| code | 含义 |
|---|---|
| `-32700` | Parse error（非法 JSON） |
| `-32600` | Invalid Request |
| `-32601` | Method not found |
| `-32602` | Invalid params |
| `-32603` | Internal error |
| `-32000…-32099` | 服务端自定义（我们扩展为业务错误码区间） |

约定：本项目业务错误码用负域扩展（DEVELOPMENT.md §9），`result` 恒为结构化成功体，错误信息进 `error.data`。

### 批量
`params` 为数组的数组即可批量；本项目首版**不支持批量**（保持简单）。

## 2. 传输层

### 2.1 TCP / JSON Lines

- 每条消息一行 JSON，`\n` 分隔，UTF-8。
- 简单可靠；无头信息，鉴权走消息内字段或握手期。

### 2.2 WebSocket

- 标准 WebSocket 帧承载 JSON 文本消息。
- 需要子协议 `jsonrpc`（或自定义 `sixer.jsonrpc`）。
- 客户端库（Qt WebSockets / 浏览器）友好。

### 选择
- CLI 脚本用 TCP（`nc`/`curl` 简单）。
- GUI / 浏览器 / 高并发推送用 WebSocket。

## 3. 鉴权

- **Bearer token**：HTTP 语义 `Authorization: Bearer <token>`（WebSocket 握手头或首条消息 `_meta.token`）。
- token 首次启动随机生成，写 `~/.sixer/token`（0600）。
- 鉴权失败统一 `-5001`。

## 4. 事件推送 / 订阅（本项目扩展）

JSON-RPC 本身无推送。本项目约定：

- 客户端发通知 `rpc.subscribe`：`{ "topics": ["flash.progress", "debug.stateChanged"] }`。
- 服务端广播：`{ "jsonrpc": "2.0", "method": "flash.progress", "params": {...} }`（无 `id` 的通知）。
- 退订：`rpc.unsubscribe`。
- 事件载荷顶层带 `sessionId`（多核再加 `domainId`）——IMPLEMENTATION.md §11.1 约定。

## 5. 服务端实现要点（JsonRpcServer）

- asio 跑两个 acceptor（TCP + WebSocket），共享 `io_context` 线程池。
- 解析层：按行/帧拆消息 → `nlohmann::json` → 校验 `jsonrpc:"2.0"`。
- 路由：`registerMethod(name, handler)`，未注册返回 `-32601`。
- **handler 约定**：handler 返回 `sixer::Result<json>`；内部错误统一转错误响应；禁止裸抛异常（-6001）。
- **并发**：读写目标类方法串行化（Strand）；只读缓存方法可并行。
- **背压**：事件队列满时丢通知并计数，不阻塞业务线程（对应 trace 的 `lostCount` 思想）。
- 健康检查：`system.ping` 返回 `{pong}`，供 CLI/CI 探测。

## 6. 常见坑

1. **`id` 匹配**：异步回复必须回显请求 `id`，否则客户端无法关联。
2. **超大消息**：镜像校验/大内存读一次返回很大，需设消息上限（如 16MB）并提示分页。
3. **UTF-8 严格性**：非法 UTF-8 直接 `-32700`；trace printf 可能含非 UTF-8 字节，**事件通道做容错**。
4. **重连语义**：客户端断线重连后事件可能丢失，服务端提供 `target.status` 全量查询兜底。
5. **消息边界**：TCP 流必须按行切分（防止半包粘包）；WebSocket 由帧保证。
6. **时间戳格式**：统一 UTC ISO-8601（约定，见 DEVELOPMENT.md §7.5）。

## 7. 权威出处

- JSON-RPC 2.0 规范：https://www.jsonrpc.org/specification
- asio（独立版）文档：TCP/WebSocket 异步模型。
- WebSocket RFC 6455。
