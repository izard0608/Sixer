# 性能分析知识（M4 Trace / Sampler）

两条主线：**硬件 trace**（SWO/ITM，精确 tick 级，需硬件支持）和**采样 Profiler**（任意 Cortex-M 可用，统计级）。

## 1. SWO/ITM trace 原理

### 1.1 数据流

```
目标 MCU
  ITM 模块 ──stimulus 0..31 数据──► DWT/ITM 打包
  TPIU 模块 ──格式化+编码──► SWO 引脚（PA10/RX 等，1 根线）
      ▼
调试器探针（ST-Link/J-Link SWO 输入）
      ▼
OpenOCD：`trace config swo <freq>` → 原始字节流经 telnet/管道送出
      ▼
Sixer TraceController（独立读线程解析）
```

- **SWO = 单线输出**（SWD 的第三根线），通常与 SWDIO/SWCLK 一起。
- 频率：SWO 波特率（如 2MHz）必须与目标 TPIU 配置一致，否则全乱码。

### 1.2 ITM 硬件包格式（解码核心）

每个 ITM 包以 1 字节 header 开头：

```
bit7 bit6 bit5 bit4..bit0
 │    │    │     └─ port（0-31，stimulus 端口）
 │    │    └─────── source：0=ITM，1=DWT
 └────┴──────────── size：00=1字节 01=2字节 10=4字节 11=8字节
```

- **同步包**：header `0x80`（bit7=1）后跟 `00 00 00`，用于流对齐/时间同步。
- **时间戳包**：header `0x01..0x0F`，宽/窄与是否 async 编码由 ITM TCR 配置决定（常见 0x03=16bit、0x04=32bit）。
- **DWT 数据**（source=1，port 多为 0）：周期计数、事件计数等。
- 组合：真实顺序是 `header + payload + (可选时间戳)`，时间戳夹在数据之间。

### 1.3 实际解析策略（S7 实现）

1. 从 OpenOCD 收到裸字节流。
2. 先按 `0x80 00 00 00` 同步定位到"干净"起点（重同步）。
3. 逐包：读 header → 判定类型（同步/时间戳/ITM数据/DWT）→ 按 size 取 payload → 累积/分发。
4. 时间戳：按 ITM TCR 的 TSPrescaler 与 counter 位数换算为 tick。
5. 常见裁剪：**首版只解析 stimulus 0（printf）与 1–31（用户事件）+ 同步/时间戳**，DWT 事件计数可后补。

### 1.4 printf 重定向

- 目标端把 `fputc`/`_write` 重定向到 `ITM_SendChar`（写 `ITM_STIM0`，需先查 FIFO 就绪）。
- 对应 `CoreDebug::DEMCR.TRCENA` 置位 + `ITM_TCR`（ITMENA）+ `ITM_TER` 端口使能。
- 收到 stimulus 0 的字节流按字符串拼接，即 printf 输出。

## 2. DWT 计数器

- `DWT->CYCCNT`（`0xE0001004`）：自由运行的周期计数器（需先使能 `DEMCR.TRCENA` + `DWT_CTRL.CYCCNTENA`）。
- 用法：函数耗时 = 采样点前后差值 / 内核频率；中断延迟、ISR 占比。
- **校准采样器**：用 CYCCNT 测量"halt→读PC→resume"的开销，从统计中扣除，抑制 Heisenberg 扰动。

## 3. 采样 Profiler（无硬件方案）

### 3.1 方法

```
循环：
  1. halt 目标
  2. 读 PC（RDP `?` + `g`）
  3. resume
  4. 等一个采样周期
统计 PC 直方图 → 用 ELF 符号表映射为函数 → 函数级占比 → 火焰图
```

- 周期默认 1ms；短则扰动大、长则分辨率低。
- 采样期间目标被反复打断，实时性要求高的外设会受影响（告知用户）。

### 3.2 统计与偏差

- 采样点落在中断内时，PC 属于 ISR——需要 `IPSR`（xpsr 低 9 位）区分线程/中断上下文。
- 调用链：Cortex-M 无帧指针约束，需 DWARF CFI 或 LR 回退才能重建完整栈；**首版可只做扁平函数占比**，调用链作为增强。
- 丢弃统计：halt 失败/超时的样本计入 `dropCount`，不能静默丢失。

### 3.3 输出格式（火焰图）

- 核心只出 `ProfileData`（`sampleCount` + `trees`），渲染在客户端。
- Speedscope JSON 兼容格式（`shared`/`tree`），或直接生成火焰图 SVG。
- 样例见 DEVELOPMENT.md §8.3。

## 4. 常见坑

1. **TRCENA 未置位** → 整条 trace 流全是垃圾/无输出（Cortex-M 最大坑）。
2. **SWO 频率不匹配** → 字节错位，表现为乱码；配置必须写进 targets 模板。
3. **trace 缓冲溢出** → 丢包（`-4002`）；用 `lostCount` 统计而非崩溃。
4. **时间戳换算依赖 ITM TCR 配置** → 目标固件侧配置必须可查，否则 tick 不可信。
5. **采样对实时性目标有扰动** → 默认 1ms，提供更粗周期选项，文档里明示。
6. **NRZ vs Manchester**：部分探针/目标用 Manchester 编码；首版只支持 UART-NRZ，必要时加解码。
7. **多核 trace**（P4）：每个核有独立 ITM/TPIU，需要按域区分事件（对应 `domainId` 约定）。

## 5. 权威出处

- ARM《CoreSight Architecture Specification》（ITM/TPIU 包格式的权威）。
- ARM《Cortex-M3/M4 Devices Generic User Guide》（DWT/CYCCNT 寄存器）。
- Speedscope 格式：github.com/alaricci/speedscope 的 JSON schema。
