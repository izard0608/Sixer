# Cortex-M 架构知识（M1/M3/M4）

本项目首发目标架构。理解寄存器模型、内存映射、异常、调试/跟踪组件，才能正确实现调试、反汇编与 trace。

## 1. 寄存器模型（对应架构无关 `RegisterBank`）

| 寄存器 | 说明 |
|---|---|
| `r0–r12` | 通用寄存器 |
| `sp`（r13） | 栈指针，始终指向当前栈（MSP/PSP 的别名） |
| `lr`（r14） | 链接寄存器 |
| `pc`（r15） | 程序计数器 |
| `xpsr` | 程序状态字：`N Z C V`（bit31-28）、`T`（bit24，1=Thumb）、`IPSR[8:0]`（当前异常号） |
| `msp` / `psp` | 主栈指针 / 进程栈指针 |
| `primask` / `basepri` / `faultmask` / `control` | 中断屏蔽与模式控制 |

要点：
- **`T` 位永远为 1**（Cortex-M 只支持 Thumb/Thumb-2）。
- 读 `sp` 与读 `msp`/`psp` 的关系由 `control` 位决定——调试器通常给用户同时暴露两者。
- 硬 fault 时寄存器来自栈帧（见 §3）。

## 2. 内存映射（典型 32 位）

| 区间 | 用途 |
|---|---|
| `0x00000000–0x1FFFFFFF` | 代码区：flash 通常 `0x08000000`（可别名到 `0x00000000`） |
| `0x20000000–0x3FFFFFFF` | SRAM |
| `0x40000000–0x5FFFFFFF` | 外设 |
| `0xE0000000–0xE00FFFFF` | 系统级调试组件（PPB） |

## 3. 向量表与异常模型（硬 fault 调试的知识）

- 向量表在 `0x00000000` 或 `VTOR`（SCB+0x08）指向的地址。
- 表项：`[0]` 初始 MSP，`[1]` 复位向量，`[2]` NMI，`[3]` HardFault，后面是外设中断。**每项是地址，最低位=1（Thumb）**。
- 异常进入时硬件自动压栈：`r0,r1,r2,r3,r12,lr,pc,xpsr`（8 个寄存器）到当前栈。
- **HardFault 是调试高频场景**：fault 时 `lr` 的第 2 位（EXC_RETURN.0x2）指示栈是 MSP 还是 PSP；从栈帧里取 `pc`（压栈时是被打断的位置）。

## 4. 调试组件（CoreSight）

| 组件 | 地址 | 作用 |
|---|---|---|
| ITM | `0xE0000000` | 指令跟踪宏单元，stimulus 端口 0–31（trace 知识见 perf-analysis.md） |
| DWT | `0xE0001000` | 数据监视/周期计数（CYCCNT）、比较器 |
| FPB | `0xE0002000` | Flash 补丁单元 → 硬件断点（通常 6 个比较器） |
| TPIU | `0xE0040000` | 跟踪端口接口单元，把 trace 流送 SWO 引脚 |
| ROM 表 | `0xE00FF000` | 调试组件枚举 |

**使能 trace 的关键**：`CoreDebug::DEMCR`（`0xE000EDFC`）的 **bit24 = TRCENA** 必须置 1，否则所有 trace 组件无效。这是 trace 功能最常见的前置 bug。

## 5. 暂停/恢复机制

- 通过 Core Debug 寄存器 `DHCSR`（`0xE000EDF0`）控制：`C_DEBUGEN | C_HALT`（halt）、`C_STEP`（单步）、清除 `C_HALT` 恢复。
- OpenOCD/gdb 用 RDP 包间接控制，我们不直接写 DHCSR（除非做原生 JLink 后端）。
- **暂停的语义**：halt 后程序停在下一条指令；PC 可被修改后继续（`c`）。

## 6. Thumb-2 与反汇编（disasm 子模块的知识）

- Cortex-M 执行 Thumb-2 混合：16 位 Thumb 与 32 位 Thumb-2 指令混排，无对齐限制。
- 反汇编必须**逐条跟踪模式**：
  - 从符号表 / 向量表得到入口指令宽度；
  - `IT`（if-then）块会影响后续指令的条件与宽度识别；
  - `BL`（带位 31 的 32 位）宽度判定要靠解码器（Capstone 会处理）。
- 用 Capstone 时：ARM 模式需要为每个 `cs_disasm` 调用指定 `CS_MODE_THUMB`（Cortex-M 只读 Thumb）。
- 常见解码坑：在中间地址开始反汇编会错位（镜像对齐问题），调试器一般按符号/对齐边界取窗口。

## 7. 复位语义

- `reset`（软件）跳到复位向量；是否自动运行取决于配置。
- 调试场景常用"复位后停在复位向量"（`reset halt` 语义），便于从入口单步。

## 8. 常见坑

1. **PC 最低位 = Thumb 标志**：符号表/断点地址要把 bit0 清掉；跳转时保留 bit0。
2. **`xpsr.T` 决定反汇编模式**：不要仅凭地址低 4 位猜。
3. **HardFault 看栈帧而非寄存器**：fault 时当前寄存器不是打断点的值。
4. **调试期间外设仍在跑**（如看门狗）：长期 halt 会被 WDT 复位，调试会话要处理。
5. **flash 内断点用硬件断点（Z1）**，SRAM 内可用软件断点（Z0）——对应 RDP 的 Z 类型。

## 9. 权威出处

- ARM 官方：《Cortex-M3/M4 Devices Generic User Guide》（寄存器、异常）、CoreSight Architecture Specification（DWT/ITM/TPIU）。
- 反汇编参考：ARM Architecture Reference Manual (Thumb-2 指令编码)。
