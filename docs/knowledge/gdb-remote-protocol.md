# GDB Remote Serial Protocol（RDP）知识（M1/M3）

RDP 是 gdb 与被调试目标（或 OpenOCD）之间的通信协议。本项目自研 RDP 客户端（P2，IMPLEMENTATION.md §4.3 的最小子集），拿到 halt/resume/单步/断点/寄存器/内存的精细控制，形成 Keil 级调试体验。

## 1. 帧格式

```
$<data>#<checksum>
```

- `<checksum>` = data 各字节求和后 mod 256，两位小写十六进制。
- 接收方回 `+`（确认）或 `-`（否定）。发送方收到 `-` 重发。
- 支持 binary 转义：`}`（0x7D）+ 字符 ^0x20 表示转义；`#`、`$`、`}`、`*` 需要转义。

数据方向：
- 客户端 → 服务器：`<command>`，如 `g`、`m1000,10`。
- 服务器 → 客户端：`<reply>`，如十六进制数据、`OK`、`E<errcode>`（错误）。
- 服务器主动通知：以 `%` 开头（异步事件，本项目不依赖）。

## 2. 状态查询与停止回复（stop reply）

- `?` → 询问停止原因。回复形如 `S05` 或 `T05 <reg>:<value>;...`。
  - `S<sig>`：信号号，十六进制。**5 = SIGTRAP**（断点命中），19 = SIGSTOP（手动 halt）。
  - `T<sig>`：额外携带寄存器快照，如 `T05 r0:12345678;pc:08001234;`。
- halt 语义：客户端发 `\x03`（0x03 单字节，无需帧包裹）中断运行中的目标。

## 3. 核心命令表（本项目最小子集）

| 命令 | 格式 | 说明 |
|---|---|---|
| 状态 | `?` | 停止原因 |
| 读寄存器 | `g` | 全部寄存器，按 target description 顺序的十六进制字节流 |
| 写寄存器 | `G<hex>` | 全部寄存器（一般不常用，优先 `P`） |
| 读单寄存器 | `p<regnum>` | 单个寄存器 |
| 写单寄存器 | `P<regnum>=<hex>` | 单个寄存器 |
| 读内存 | `m<addr>,<len>` | 十六进制字节 |
| 写内存 | `M<addr>,<len>:<hex>` | 一次性写（也可 `X` 用 binary） |
| 单步 | `s` | 单步 |
| 继续 | `c` | 继续运行（可带地址 `c<addr>`） |
| 插入断点 | `Z<type>,<addr>,<len>` | type: 0=软件内存断点, 1=硬件断点, 2=写监视, 3=读监视, 4=读写监视 |
| 移除断点 | `z<type>,<addr>,<len>` | |
| 协商 | `qSupported:...` | 特性协商，回复 `PacketSize=...;QStartNoAckMode+;...` |
| 特性 | `qXfer:...` | 传输 XML（target description 等） |
| 断开 | `D` | 分离 |

## 4. 断点语义（对应 BreakpointKind）

| Z 类型 | BreakpointKind | 原理 | 注意 |
|---|---|---|---|
| `Z0` | Software | 覆盖为 BKPT 指令，命中后需自动恢复原指令 | 会破坏代码窗口：缓存被覆盖的原始字节，单步过时恢复 |
| `Z1` | Hardware | 用 FPB 比较器（Cortex-M 硬件） | 数量有限（FPB 通常 6 个） |
| `Z2` | ReadWatch / `Z3` Read / `Z4` ReadWrite | 用 DWT 比较器 | 数量有限（DWT COMP 通常 4 个） |

软件断点（Z0）命中流程：
1. 命中后目标停在断点地址。
2. 恢复原指令、单步、再重新插入断点、继续——这是"断点陷阱处理"，必须实现，否则第二次永远命中不了。

## 5. Target Description（寄存器名的来源）

- `qXfer:features:read:target.xml:<offset>,<length>` 返回 XML，定义寄存器顺序与名称。
- 例如 ARM v7-M 的 XML 里寄存器顺序：
  `r0..r12, sp(r13), lr(r14), pc(r15), xpsr, msp, psp, primask, basepri, faultmask, control`。
- 我们的架构无关 `RegisterBank`（IMPLEMENTATION.md §4.1）就从这里取 `ArchInfo.coreRegs`。
- OpenOCD 对 Cortex-M 发送固定 XML；其他架构可用该机制动态获取。

## 6. 帧处理状态机（实现要点）

```
IDLE --发送命令--> WAIT_ACK --'+'--> WAIT_REPLY --'$...#'(校验)--> PARSE
                        |                              |
                        '-（重发，限1次）                 '-校验失败--> NACK重发
```

- 解析必须以 `$` 开始、`#` 结束；计算校验和对比。
- 超时（如 1s）重发一次；两次失败 → 错误码 `-1002`。
- 异步场景：手动 `\x03` 后等待停止回复；也可能先收到 `T05...` 再收到 `OK`。

## 7. 常见坑

1. **字节序**：`g`/`m` 返回的都是小端十六进制字节流，不是大端十六进制数字串。比如 0x08001234 在内存返回为 `34 12 00 08`。
2. **`p`/`P` vs `g`/`G`**：读全部寄存器用 `g`，但写寄存器优先 `P`（避免整包写入被目标拒绝）。
3. **`\x03` 不用帧包裹**：直接发裸字节 0x03，加 `$...#` 反而无效。
4. **`qSupported` 必须先发**：部分服务器依赖它决定是否启用 `QStartNoAckMode`、binary 等特性。
5. **地址与长度是十六进制**：`m08001234,10`（无 `0x` 前缀）。
6. **stop reply 的 `T` 包里的寄存器名可能用编号**：解析时同时支持 `pc:...` 名称形式和编号形式。
7. **单步可能停在 SW 断点前的 trap**：Cortex-M 上 `s` 与 SW 断点的交互需要额外恢复逻辑（见 §4 陷阱处理）。

## 8. 权威出处

- GDB 手册附录 "Remote Serial Protocol"（gdb 文档）。
- OpenOCD `src/target/armv7m.c` / `src/rtos/` 里的 RDP 实现可作为参考实现。
- 实测工具：`nc localhost 3333` 手工发 `$g#` 观察回复（注意需要算校验和）。
