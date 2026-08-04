# 性能分析知识（M4 Trace / Sampler）

## 0. 你之前的"性能测量"

在 Keil 里做机器人项目，你可能用过这些方式测性能：

- GPIO 翻转 + 逻辑分析仪/示波器看波形宽度
- SysTick 定时器记微秒
- Keil 的 "Event Recorder"（如果用过）

这些方式要么需要额外硬件，要么精度有限，要么只能测几个点。Sixer 提供两条路径，都不需要额外的硬件（除了 SWO 线）：

| 路径 | 精度 | 要求 | 类比 |
|---|---|---|---|
| **SWO/ITM Trace** | 精确到每个 printf/事件 | 需要 SWO 引脚 + ITM 支持（你 STM32 板子上有） | 硬件 tracer——像逻辑分析仪挂在内部总线 |
| **采样 Profiler** | 统计级（~1ms） | **任何 Cortex-M**，不需要 SWO | 反复暂停芯片看 PC，统计热点——像 Keil 的 Performance Analyzer |

---

## 1. SWO/ITM Trace

### 1.1 数据流

```
ST-Link 调试器上的 SWO 引脚 ←── 芯片 SWO 引脚
      ↑
   TPIU（打包+串行化）
      ↑
   ITM（收集 trace 数据，32 个"通道"）
      ↑
你的代码：ITM_SendChar(port0, 'a') / DWT 硬件事件
```

你的 ST-Link 调试器不光有 SWDIO 和 SWCLK 两根线——还有第三根 **SWO**。如果你板子上的 SWO 没接出来，trace 功能就不可用。

### 1.2 ITM 包格式

每个包 1 字节 header：

```
bit7 bit6 bit5 bit4..bit0
 │    │    │     └─ port 号（0-31）
 │    │    └─────── source: 0=ITM软件, 1=DWT硬件
 └────┴──────────── payload 大小: 00=1B 01=2B 10=4B 11=8B
```

包类型：

| 包 | 格式 | 用途 |
|---|---|---|
| 同步包 | `0x80` + `00 00 00` | 流对齐。解析出错后从下一个同步包重来 |
| ITM 数据 | header + payload（1-8B） | port 0=printf, port 1-31=自定义事件 |
| 时间戳包 | `0x01–0x0F` + timestamp | 标记时间，重建时间线 |

### 1.3 printf 重定向（不用 UART）

目标固件端把 `printf` 重定向到 ITM port 0：

```c
// 类似你写的 _write() 重定向到 USART，这次重定向到 ITM
int _write(int fd, char* buf, int len) {
    for (int i = 0; i < len; i++) {
        while (!(ITM->PORT[0].u32 & 1)); // 等 FIFO 有空位
        ITM->PORT[0].u8 = buf[i];
    }
    return len;
}
```

优势：不占用 UART 引脚，波特率可达 MHz 级。

### 1.4 前置条件（四个都要开）

1. `CoreDebug::DEMCR.TRCENA = 1`（总开关——不开全废）
2. `ITM_TCR.ITMENA = 1`（ITM 模块使能）
3. `ITM_TER` 对应 port 位 = 1（你用哪个 port 开哪个）
4. SWO 频率 = TPIU 配置频率（**不匹配 = 乱码**——和 UART 波特率不匹配一样）

---

## 2. 采样 Profiler（不需要 SWO）

### 2.1 怎么做

```
循环（默认每 1ms 一次）：
  1. RDP 发 c 包：halt 芯片
  2. RDP 发 g 包：读全部寄存器 → 拿 PC
  3. 读 xpsr.IPSR：区分线程模式 vs 中断上下文
  4. RDP 发 c 包：resume 芯片
  5. PC 直方图 → 映射到 ELF 符号表 → 函数名 → 火焰图
```

### 2.2 关键考量

- **采样周期 1ms**：太短→频繁打断芯片（像 FreeRTOS 的 tick 太快影响吞吐），太长→分辨率低
- **halt 开销**：每次 halt→读→resume 本身需要时间，用 DWT CYCCNT 测量后从统计中扣除
- **丢弃统计**：halt 失败/超时的样本计入 `dropCount`，不能装作没事
- **输出**：`ProfileData{sampleCount, trees}`——渲染在客户端，兼容 Speedscope JSON 格式

---

## 3. DWT 周期计数器

- `DWT->CYCCNT`（地址 `0xE0001004`）：自由运行 32 位计数器，每个 CPU 周期 +1
- 使能：`DEMCR.TRCENA` + `DWT_CTRL.CYCCNTENA`
- 用途：测代码段精确耗时（前后差值 ÷ CPU 主频 = 时间）。类似你用 SysTick 但精度是 1 个周期不是 1ms

---

## 4. 常见坑

1. **TRCENA 不开 → trace 全无**：排查第一步——就和你查 STM32 外设先查 RCC 时钟一样。
2. **SWO 频率不匹配 → 乱码**：和 UART 波特率不匹配一样。
3. **缓冲区溢出 → 丢包**：用 `lostCount` 统计，别崩溃。"丢包"比"阻塞"好。
4. **采样有扰动**：1ms halt 对电机 PWM 等硬实时外设有影响——让用户可选更长周期。
5. **printf 可能含非 UTF-8 字节**：trace 通道要容错。

## 5. 权威出处

- ARM CoreSight Architecture Specification（ITM/TPIU 包格式）
- ARM Cortex-M3/M4 Devices Generic User Guide（DWT/CYCCNT）
- Speedscope JSON schema：github.com/jlfwong/speedscope
