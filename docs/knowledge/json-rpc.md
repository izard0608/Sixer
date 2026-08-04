# JSON-RPC 知识（M5 服务层）

## 0. 你把机器人控制封装成 API，这里就是把硬件操作封装成 API

你在机器人项目里可能写过一个 `RobotController` 类，外面通过 UART/SPI/CAN 发指令。Sixer 的服务层做同样的事——把硬件操作（烧写、调试、trace）封装成一套网络 API，GUI/CLI/AI 通过这套 API 控制硬件。

通信协议用的是 **JSON-RPC 2.0**：一个轻量的远程调用协议，消息体是 JSON。

---

## 1. JSON-RPC 2.0 消息

### 请求

```json
{"jsonrpc": "2.0", "id": 1, "method": "flash.program", "params": {"image": "firmware.elf"}}
```

| 字段 | 说明 |
|---|---|
| `jsonrpc` | 协议版本，固定 `"2.0"` |
| `id` | 请求编号。回复时回显，让客户端关联"这个回复对应哪个请求" |
| `method` | 方法名，如 `flash.program` |
| `params` | 参数，json 对象或数组 |

无 `id` = **通知**（不需要回复）。服务端推送事件就用通知。

### 成功响应

```json
{"jsonrpc": "2.0", "id": 1, "result": {"ok": true, "bytes": 131072}}
```

### 错误响应

```json
{"jsonrpc": "2.0", "id": 1, "error": {"code": -3001, "message": "Image invalid", "data": {"file": "firmware.elf"}}}
```

标准错误码：

| code | 含义 |
|---|---|
| `-32700` | 发过来的不是合法 JSON |
| `-32600` | 缺少必要字段 |
| `-32601` | 方法名没注册——"没有这个 API" |
| `-32602` | 参数不对 |
| `-32603` | 内部未知错误 |

---

## 2. 传输

- **TCP / JSON Lines**：每行一个 JSON，`\n` 分隔。简单、脚本友好。
- **WebSocket**：浏览器/GUI 友好。

首版双传输都支持。

---

## 3. 鉴权

- 首次启动生成随机 token → 写到 `~/.sixer/token`（仅 owner 可读）
- 每个请求带 token。鉴权失败 → `-5001`
- 类似你的机器人项目里 UART 通信带校验码——但更简单

---

## 4. 事件推送（对 JSON-RPC 的扩展）

JSON-RPC 本身只有"请求→响应"。Sixer 加了"服务端主动推"：

**订阅**：客户端告诉服务端"我关心哪些话题"
```json
{"jsonrpc":"2.0", "id":2, "method":"rpc.subscribe", "params":{"topics":["flash.progress"]}}
```

**推送**：服务端发通知（无 id）
```json
{"jsonrpc":"2.0", "method":"flash.progress", "params":{"sector":3,"total":12}}
```

---

## 5. 常见坑

1. **`id` 必须回显**：回复不带你请求的 `id`，客户端不知道这是哪个请求的结果。
2. **TCP 黏包/半包**：按 `\n` 切分时要注意——一行 JSON 可能分两次到达，也可能多行一起到达。
3. **超大消息**：读 1MB 内存 dump → 设上限（16MB），超了提示分页。

## 6. 权威出处

- JSON-RPC 2.0 规范：https://www.jsonrpc.org/specification
