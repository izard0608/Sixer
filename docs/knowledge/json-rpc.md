# JSON-RPC 知识（M5 服务层）

## 0. 如果你不熟悉：什么是 RPC？

**RPC（Remote Procedure Call）= 远程过程调用**。简单说：像调用本地函数一样调用远程服务。

```cpp
// 本地调用：
int result = add(1, 2);

// 远程调用（RPC）：背后是网络消息
// 客户端发: {"method": "add", "params": [1, 2]}
// 服务端回: {"result": 3}
```

Sixer 是一个**headless 服务**——GUI、CLI、AI 代理都在进程外，通过网络协议和核心服务通信。这个通信协议就是 **JSON-RPC 2.0**。

---

## 1. JSON-RPC 2.0 消息格式

### 请求

```json
{
  "jsonrpc": "2.0",
  "id": 1,
  "method": "flash.program",
  "params": {"image": "firmware.elf"}
}
```

| 字段 | 说明 |
|---|---|
| `jsonrpc` | 固定 `"2.0"` |
| `id` | 数字或字符串，请求方用来关联回复。**通知**（不需要回复）时省略 |
| `method` | 方法名，如 `flash.program`、`target.halt` |
| `params` | 参数，可以是对象 `{}` 或数组 `[]` |

### 成功响应

```json
{"jsonrpc": "2.0", "id": 1, "result": {"ok": true, "bytes": 131072}}
```

### 错误响应

```json
{
  "jsonrpc": "2.0",
  "id": 1,
  "error": {
    "code": -3001,
    "message": "Image file is invalid",
    "data": {"file": "firmware.elf", "reason": "ELF header corrupt"}
  }
}
```

### 标准错误码

| code | 含义 |
|---|---|
| `-32700` | 解析错误：发来的不是合法 JSON |
| `-32600` | 无效请求：缺少必要字段 |
| `-32601` | 方法未找到：方法名未注册 |
| `-32602` | 参数无效：参数类型/数量不匹配 |
| `-32603` | 内部错误（兜底，不应长期出现） |

Sixer 把自己的业务错误码（-1xxx 到 -6xxx）也放在 `error.code` 里，和标准错误码一起统一处理。

---

## 2. 传输层

### TCP / JSON Lines

一条消息 = 一行 JSON，`\n` 分隔，UTF-8 编码。简单可靠。

```
{"jsonrpc":"2.0","id":1,"method":"target.halt","params":{}}\n
{"jsonrpc":"2.0","id":1,"result":{"pc":"0x08001234"}}\n
```

### WebSocket

标准 WebSocket 帧承载 JSON 文本。浏览器和 GUI 客户端更友好。首版双传输都支持：CLI 走 TCP，GUI 走 WebSocket。

---

## 3. 鉴权

- **Bearer Token**：第一次启动时随机生成，写到 `~/.sixer/token`（仅 owner 可读，权限 0600）
- TCP：握手后第一条消息携带 token
- WebSocket：握手头 `Authorization: Bearer <token>`
- 鉴权失败 → `-5001`

---

## 4. 事件推送（本项目对 JSON-RPC 的扩展）

JSON-RPC 本身只定义了"请求→响应"，没有"服务端主动推消息"的能力。Sixer 扩展了通知机制：

### 订阅

```
客户端 → 服务端: {"jsonrpc":"2.0", "method":"rpc.subscribe", "params":{"topics":["flash.progress","debug.stateChanged"]}}
```

### 服务端推送（通知，无 id）

```
服务端 → 客户端: {"jsonrpc":"2.0", "method":"flash.progress", "params":{"sector":3,"totalSectors":12}}
```

### 退订

```
客户端 → 服务端: {"jsonrpc":"2.0", "method":"rpc.unsubscribe", "params":{"topics":["flash.progress"]}}
```

---

## 5. 服务端实现要点

- **传输**：asio 跑 TCP acceptor + WebSocket acceptor，共享线程池
- **解析**：按行（TCP）或帧（WebSocket）拆消息 → `nlohmann::json` 解析 → 校验 `jsonrpc: "2.0"`
- **路由**：`registerMethod("flash.program", handler)`，未注册返回 `-32601`
- **Handler 约定**：返回 `sixer::Result<Json>`；内部异常统一转 `error` 响应；禁止裸抛异常
- **并发**：修改设备状态的方法串行化（Strand），只读方法可并行
- **背压**：事件队列满时丢弃通知并计数，不阻塞业务线程

---

## 6. 常见坑

1. **`id` 必须回显**：异步回复不带请求的 `id`，客户端无法关联"这个结果对应哪个请求"。
2. **消息边界**：TCP 流按行切分——要注意半包（一行被切成两次到达）和粘包（多行一次性到达）。
3. **UTF-8 严格性**：非法 UTF-8 直接 `-32700`。唯一例外是 trace printf 通道——可能含非 UTF-8 字节，做容错处理。
4. **重连语义**：断线重连后旧订阅失效，需重新订阅 + `target.status` 全量兜底。
5. **超大消息**：内存 dump 可能几 MB。设大小上限（16MB），超了提示分页。

## 7. 权威出处

- JSON-RPC 2.0 规范：https://www.jsonrpc.org/specification
- WebSocket RFC 6455
