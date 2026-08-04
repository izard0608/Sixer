# 性能分析知识（M4 Trace / Sampler）

## 0. 如果你不熟悉：怎么测量单片机程序的性能？

电脑上测性能很简单：`time` 命令、perf、火焰图。单片机没有操作系统帮你在后台采样——你需要**硬件帮忙**或者**自己动手暂停芯片**。

Sixer 提供两条路径：

| 路径 | 原理 | 精度 | 硬件要求 |
|---|---|---|---|
| **SWO/ITM Trace** | 芯片自己把"我刚执行了什么"通过一根线推出来 | 精确到每条指令 | 需要 SWO 引脚 + 支持 ITM 的芯片 |
| **采样 Profiler** | 调试器周期性暂停芯片 → 读 PC → 恢复 → 统计 | 统计级（~1ms 间隔） | **任何 Cortex-M 都行** |

---

## 1. SWO/ITM Trace

### 1.1 数据怎么流出来

```
芯片内部:
  ITM ──打包 stimulus 数据──► TPIU ──编码+串行化──► SWO 引脚（1 根线）
                                                            │
                                              调试器（ST-Link）收
                                                            │
                                              OpenOCD 经 telnet/管道送出原始字节流
                                                            │
                                              Sixer TraceController 解析
```

- **ITM**（Instrumentation Trace Macrocell）：芯片内部收集 trace 数据的模块。有 32 个"端口"（stimulus port），port 0 通常是 printf，port 1-31 是用户自定义事件。
- **TPIU**（Trace Port Interface Unit）：把 ITM 的并行数据打包成串行流，从 SWO 引脚推出去。
- **SWO**（Serial Wire Output）：SWD 调试接口的第三根线（另两根是 SWDIO 和 SWCLK）。**频率必须匹配**——目标是 2MHz，调试器也得配 2MHz，否则全是乱码。

### 1.2 ITM 包的格式

每个包以一个 header 字节开头：

```
bit7 bit6 bit5 bit4..bit0
 │    │    │     └─ port（0-31）：数据从哪个 stimulus 端口来
 │    │    └─────── source：0=ITM 数据, 1=DWT 硬件事件
 └────┴──────────── size：00=1字节 01=2字节 10=4字节 11=8字节
```

几种包类型：

| 包类型 | header | 含义 |
|---|---|---|
| 同步包 | `0x80` + `00 00 00` | 用于流对齐。解析出错后从同步包重新开始 |
| ITM 数据 | 见上表 | payload 是 stimulus 端口的数据 |
| 时间戳包 | `0x01–0x0F` | 标记时间，用于时间线重建 |
| DWT 事件 | source=1 | 硬件周期计数等 |

### 1.3 解析策略（S7 实现）

1. 收到裸字节流
2. 找 `0x80 00 00 00`（同步包），从此处开始
3. 逐包：读 header → 判类型 → 按 size 取 payload → 分发
4. port 0 = printf 字符串（累积拼接）
5. port 1-31 = 用户事件（按 port 号分类）

### 1.4 printf 重定向

芯片端的 printf 怎么走到 SWO 的？答案：重定向 `_write` / `fputc`。

```c
// 目标固件里（简化示意）
int _write(int fd, char* buf, int len) {
    for (int i = 0; i < len; i++) {
        while (!(ITM->PORT[0].u32 & 1));  // 等 FIFO 有空位
        ITM->PORT[0].u8 = buf[i];          // 写一个字节
    }
    return len;
}
```

每次 `printf("hello")` → `_write` 把 `hello` 逐字节写入 ITM stimulus port 0 → TPIU 打包 → SWO 输出 → OpenOCD → Sixer。

### 1.5 前置条件（缺一不可）

1. `CoreDebug::DEMCR.TRCENA` = 1（总开关）
2. `ITM_TCR.ITMENA` = 1（ITM 使能）
3. `ITM_TER` 对应端口位 = 1（端口使能）
4. SWO 频率 = TPIU 配置频率（不匹配 = 乱码）

---

## 2. 采样 Profiler（无硬件依赖）

### 2.1 怎么做

```
循环直到用户停止:
  1. halt 芯片（通过 RDP \x03 或 telnet halt）
  2. 读 PC（RDP g 包或 telnet reg pc）
  3. 读 xpsr 拿 IPSR（区分线程 vs 中断上下文）
  4. resume 芯片（RDP c 或 telnet resume）
  5. 等一个采样周期（默认 1ms）
统计: PC 直方图 → ELF 符号表映射为函数名 → 火焰图
```

### 2.2 关键考量

- **采样周期**：默认 1ms（1000 Hz）。太短 = 芯片频繁被打断，扰动大。太长 = 分辨率低。
- **halt 开销**：每次 halt→读→resume 本身需要时间（用 DWT CYCCNT 测量后从统计中扣除）。
- **中断 vs 线程**：需要区分 PC 落在中断里还是主循环里——从 xpsr 低 9 位（IPSR）判断：0 = 线程模式，非 0 = 中断号。
- **丢掉不合格的样本**：halt 失败/超时的样本计入 `dropCount`，不能静默丢弃。

### 2.3 输出：火焰图

核心产出 `ProfileData{sampleCount, trees}`——渲染在客户端（GUI/CLI），兼容 Speedscope JSON 格式。不做 SVG 生成，那是渲染层的事。

---

## 3. DWT 周期计数器

- `DWT->CYCCNT`（地址 `0xE0001004`）：自由运行的 32 位周期计数器
- 使能：`DEMCR.TRCENA` + `DWT_CTRL.CYCCNTENA`
- 用途：测量一段代码的精确时钟周期数（读取前后差值 ÷ CPU 主频 = 时间）
- 校准采样器：用 CYCCNT 测量"hal→读 PC→resume"耗时，从统计中扣除

---

## 4. 常见坑

1. **TRCENA 未置位 → trace 全无**：所有 trace 功能排查第一步。
2. **SWO 频率不匹配 → 乱码**：配置必须写进 targets 模板，确保一致。
3. **trace 缓冲溢出 → 丢包**：用 `lostCount` 统计，不要崩溃。消费者跟不上生产者就接受丢包。
4. **时间戳换算依赖 ITM TCR 配置**：目标固件侧 ITM TCR 可查到分频和位宽，否则 tick 不可信。
5. **采样扰动**：1ms 周期对硬实时外设（如电机 PWM）有影响，让用户可选更长周期。
6. **printf 含非 UTF-8 字节**：trace 通道做容错，不要因一个坏字节丢弃整个包。

## 5. 权威出处

- ARM CoreSight Architecture Specification（ITM/TPIU 包格式）
- ARM Cortex-M3/M4 Devices Generic User Guide（DWT/CYCCNT）
- Speedscope JSON schema：github.com/jlfwong/speedscope
