# Cortex-M 架构知识（M1/M3/M4）

## 0. STM32 芯片里面到底有什么

你在 CubeMX 里选 `STM32F407VGT6`，在 Keil 里选 `ST-Link Debugger`，一切正常。但 Sixer 需要直接和芯片内部的**调试硬件**对话，所以得知道芯片里面除了 CPU 还有什么。

```
你用的 STM32 芯片（如 STM32F407）
┌─────────────────────────────────────────┐
│  Cortex-M4 核心（ARM 设计）              │
│  r0..r15, xpsr, FPU                     │
├─────────────────────────────────────────┤
│  Flash 1MB（你的程序存在这）             │
│  SRAM 192KB（变量、栈、堆）              │
│  外设 GPIO/UART/SPI/I2C/TIM...          │
├─────────────────────────────────────────┤
│  CoreSight 调试组件（ARM 设计）           │
│  FPB/DWT/ITM/TPIU —— Sixer 最关心的部分 │
└─────────────────────────────────────────┘
```

CubeMX 帮你配的是**外设**（时钟树、GPIO、UART…），Keil 帮你操作的是**调试组件**。Sixer 要做 Keil 做的事，就得理解 CoreSight。

---

## 1. 寄存器模型（对应 `RegisterBank`）

### 1.1 通用寄存器（你 debug 时在 Keil 寄存器窗口看到的那些）

| 寄存器 | 说明 |
|---|---|
| `r0–r12` | 通用。函数参数放 r0–r3，返回值放 r0 |
| `r13` / `sp` | 栈指针。MSP=主栈，PSP=进程栈（RTOS 任务用） |
| `r14` / `lr` | 链接寄存器：存函数返回地址 |
| `r15` / `pc` | 程序计数器：当前指令地址。**修改 pc = 跳转** |

### 1.2 特殊寄存器

| 寄存器 | 说明 |
|---|---|
| `xpsr` | 程序状态字。`N Z C V`（条件码，bit31-28）、`T`（bit24，永远是 1——Cortex-M 只执行 Thumb 指令）、`IPSR`（bit8-0，当前异常号。0=线程模式，非0=中断号） |
| `msp` / `psp` | 双栈指针。FreeRTOS 里每个任务用 PSP，内核/HardFault 用 MSP |
| `primask` | 写 1=屏蔽所有可屏蔽中断（类似 `__disable_irq()`） |

Sixer 的 `RegisterBank` 按**名称**（`"pc"`、`"r0"`）访问，不按索引。新增 RISC-V 芯片时只改后端，上层代码不动。

---

## 2. 内存布局

Cortex-M 是 32 位地址空间，分几个"大区"：

| 地址区间 | 放什么 | 你熟悉的概念 |
|---|---|---|
| `0x08000000+` | Flash（你的程序） | Keil "Download" 的目标地址 |
| `0x20000000+` | SRAM | 变量、FreeRTOS 任务栈、堆 |
| `0x40000000+` | 外设寄存器 | GPIOA->ODR 之类的地址就是映射到这 |
| `0xE0000000+` | **CoreSight 调试组件** | Keil 设断点、看寄存器都是操作这些地址 |

---

## 3. 向量表与异常（你熟悉的"中断向量表"的完整版）

STM32 的启动文件 `startup_stm32f407xx.s` 里定义了一个表：

```c
// 这就是向量表——芯片上电后硬件从这里读"第一行代码在哪"
__Vectors:
    .word _estack       // [0] 初始栈指针
    .word Reset_Handler // [1] 复位向量
    .word NMI_Handler   // [2] 不可屏蔽中断
    .word HardFault_Handler // [3] 硬件错误
    ...
```

异常进入时硬件自动做两件事：
1. **压栈**：保存 r0,r1,r2,r3,r12,lr,pc,xpsr（8 个字）到栈上——这叫"栈帧"
2. **跳转**：从向量表加载 Handler 地址，跳到那里

**调试 HardFault 的核心技能**：从栈帧里取 `pc`，它就是触发异常的指令地址——别读当前 `pc`，那已经是 HardFault_Handler 的地址了。

---

## 4. CoreSight 调试组件（这是 Keil 调试功能的硬件基础）

| 组件 | 地址 | 做什么 | 相当于 Keil 的… |
|---|---|---|---|
| **FPB** | `0xE0002000` | 硬件断点，最多 6 个（M3/M4） | 断点窗口 |
| **DWT** | `0xE0001000` | 数据监视点 + `CYCCNT` 周期计数器 | Watch 窗口 + 性能测量 |
| **ITM** | `0xE0000000` | 32 个 stimulus 端口（port 0=printf，1-31=用户事件） | 串口 printf 调试（但不占用 UART） |
| **TPIU** | `0xE0040000` | 把 ITM 数据打包从 SWO 引脚送出 | — |
| **ROM Table** | `0xE00FF000` | 调试组件索引——告诉调试器有哪些组件 | — |

### 4.1 关键使能位

所有 trace/性能功能的**总开关**：`CoreDebug::DEMCR`（地址 `0xE000EDFC`）的 **bit24 = TRCENA**。

不置 1 → DWT/ITM/TPIU 全部不工作。这是 trace 排查第一步——就像排查 STM32 外设不工作时先检查 RCC 时钟有没有开。

---

## 5. 暂停与恢复

- **halt**：通过 `DHCSR` 寄存器（`0xE000EDF0`）的 `C_DEBUGEN | C_HALT` 位。halt 后 CPU 停住，寄存器可自由读写。
- **step**：`C_STEP` 位。执行一条指令后自动重新 halt。
- **resume**：清除 `C_HALT` 位。

Sixer 通过 OpenOCD 间接控制这些——OpenOCD 负责写硬件寄存器，Sixer 只发高层命令（`halt`、`resume`、`step`）。

---

## 6. Thumb-2 指令（反汇编的基础）

Cortex-M **只执行** Thumb/Thumb-2，不执行传统 32 位 ARM 指令：
- 16 位 Thumb（紧凑）和 32 位 Thumb-2（功能全）**混排**，无对齐限制。
- `xpsr.T` 永远是 1——告诉反汇编器"我在 Thumb 模式"。
- 反汇编用 Capstone 库，模式设 `CS_MODE_THUMB`。
- 从指令中间地址开始反汇编会错位——必须从符号/对齐边界起点开始。

---

## 7. 常见坑

1. **PC bit0 = 1 表示 Thumb**：函数地址/断点地址的最低位可能是 1（Thumb 标记）。读写 pc 和断点地址时清掉 bit0。
2. **HardFault 看栈帧不是寄存器**：异常时当前 `pc` 已被替换成 handler 地址。真正出错地址在栈帧里。
3. **halt 期间外设还在跑**：WDT 不会因 halt 停止——长时间 halt 可能被 WDT 复位。和你在 Keil 里遇到的一样。
4. **Flash 里断点用硬件断点（FPB）**：Flash 不可改写，软件断点（Z0=覆盖指令为 BKPT）只能用在 RAM 里。Flash 里断点 = 硬件断点（Z1），数量有限（6 个）。
5. **TRCENA 不置位→trace 全没输出**：trace 问题的第一排查项。

## 8. 权威出处

- ARM Cortex-M3/M4 Devices Generic User Guide（寄存器、异常、调试组件）
- ARM CoreSight Architecture Specification（DWT/ITM/TPIU 精确行为）
- ARM Architecture Reference Manual — Thumb-2 指令编码
