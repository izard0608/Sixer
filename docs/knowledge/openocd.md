# OpenOCD 知识（M1 DAL）

OpenOCD（Open On-Chip Debugger）是本项目唯一直接接触的硬件后端。它是用 C 编写的开源调试器，通过 SWD/JTAG 接口控制目标，对外提供 **telnet(4444)** 命令通道和 **GDB-RDP(3333)** 调试通道。

## 1. 部署形态

- **二进制 + TCL 脚本**：OpenOCD 本体（`openocd.exe`）需要随包附带 `scripts/` 目录（内含 `interface/`、`target/`、`board/` 的 TCL 配置）。
- **版本必须锁定**（DEVELOPMENT.md 红级约束的配套）：升级 = 显式 release 动作 + golden 回归。
- 启动不是守护进程：启动后阻塞，监听两个端口，通过 `shutdown` 命令退出。

## 2. 启动与配置体系

```bash
# 典型启动（配置层级：interface → board → target）
openocd -f interface/stlink.cfg -f target/stm32f4x.cfg
# 或直接指定接口+目标
openocd -f interface/jlink.cfg -f target/stm32f4x.cfg -c "adapter speed 2000"
```

配置加载顺序：`interface/*.cfg`（调试器探针）→ `board/*.cfg`（板级，可选）→ `target/*.cfg`（MCU）。子配置用 `source [find file.cfg]` 引入，`find` 在 `scripts/` 搜索路径里查找。

关键点：**配置即执行**，TCL 脚本从上往下执行；`init` 之前是配置阶段，之后是运行阶段。命令行可以用 `-c "命令"` 注入任意 TCL 命令。

## 3. telnet 命令通道（端口 4444）

- 传输：明文 TCP，行分隔，无换行符处理（用 `\r` 或 `\n` 都能驱动命令）。
- 收到命令后输出结果，以提示符结束（提示符通常是 `> `，也可能无提示符）。
- **文本解析是最大风险点**（红级约束）：
  - 错误输出含 `Error:`、`Runtime error:`、`In procedure '...'` 等前缀；
  - 成功输出的格式随命令而异；
  - 必须对关键输出做 golden 样本回归（`tests/mocks/openocd/golden/`）。

## 4. 核心命令参考

### 4.1 目标控制

| 命令 | 作用 | 典型输出 |
|---|---|---|
| `targets` | 列出目标 | `TargetName Type Endian TapName State` |
| `halt` | 暂停目标 | `target halted due to debug-request, current mode: Thread` |
| `resume` | 继续运行 | （无输出） |
| `reset` | 复位 | `target halted due to breakpoint...`（复位到向量表） |
| `step` | 单步 | `target halted due to single-step` |
| `reg` | 列出寄存器 | 每行 `(name) value (type)` |
| `reg pc` | 读单寄存器 | `pc (32/64) 0x08001234` |

### 4.2 内存/寄存器读写

| 命令 | 作用 |
|---|---|
| `mdw <addr> [count]` / `mdb` / `mdh` | 按 32/8/16 位读内存 |
| `mww <addr> <val>` / `mwb` / `mwh` | 写内存 |
| `reg r0 0x1234` | 写寄存器 |

### 4.3 Flash（M2 核心）

| 命令 | 作用 |
|---|---|
| `flash banks` / `flash list` | 列出 flash 银行 |
| `flash info <n>` | 扇区表（大小、扇区、保护状态） |
| `flash write_image <file> <addr> erase` | 擦除+写入镜像 |
| `program <file> verify reset exit` | 一条命令完成下载（隐含 write_image + verify + reset + shutdown） |
| `verify_image <file>` | 读回比对 |
| `flash verify_image <file>` | 校验已加载的镜像 |

`program` 是 P0 首选路径，因为一次调用完成全部流程；P2 再拆成 `flash info` + `flash write_image ... erase` + `verify_image` 以获得逐扇区进度。

### 4.4 Trace（M4，S7）

| 命令 | 作用 |
|---|---|
| `trace config swo <freq>` | 配置 SWO 输出 |
| `trace start` / `trace stop` | 启停 trace |
| `itm port 0 on` | 使能 ITM stimulus 端口 |

trace 数据经 telnet 通道以二进制流送出，格式见 [perf-analysis.md](perf-analysis.md)。

## 5. 进程生命周期管理（OpenOcdProcess 的知识）

- **启动就绪探测**：启动后轮询 TCP 端口（telnet/gdb）能否连接，超时则判定失败。
- **优雅退出**：发 `shutdown`，等待进程退出；超时则强杀。
- **崩溃/拔线**：进程退出、端口消失 → 触发 `ProbeLost` 事件。
- **USB 热插拔**：探针拔出后 OpenOCD 往往直接崩溃退出，重连需要整体重启进程。
- 一个目标 = 一个 OpenOCD 进程（多目标 = 多进程，P4 多实例 DAL）。

## 6. 调试器探针（SWD/JTAG）

| 探针 | 接口 cfg | 说明 |
|---|---|---|
| ST-Link | `interface/stlink.cfg` | STM32 板载，最常见 |
| J-Link | `interface/jlink.cfg` | 需要固件更新与驱动 |
| CMSIS-DAP | `interface/cmsis-dap.cfg` | 通用，很多低成本探针用它 |

- **SWD**（2 线：SWDIO/SWCLK）是 Cortex-M 主流；**JTAG**（4 线）用于更复杂目标。`transport select swd` 选择。
- `adapter speed`（kHz）太高会导致通信不稳，默认降频排查。

### 6.1 浏览器工作台预设

浏览器工作台只暴露两种首选探针预设，避免用户手工拼接容易出错的接口配置：

| 工作台选项 | OpenOCD 配置 |
|---|---|
| ST-Link | `interface/stlink.cfg` |
| DAP-Link（CMSIS-DAP） | `interface/cmsis-dap.cfg` |

芯片预设当前覆盖 STM32F1、STM32F4、STM32H7，对应 `target/stm32f1x.cfg`、
`target/stm32f4x.cfg`、`target/stm32h7x.cfg`。连接时工作台按“探针 → 芯片 →
高级自定义配置”的顺序传递 `-f` 参数；高级配置仅用于板级文件或特殊目标。

### 6.2 芯片识别边界

OpenOCD 通常需要目标 cfg 才能初始化正确的调试链和 flash 驱动，因此不能在完全没有
目标配置时可靠地从 ST-Link/DAP-Link 反推出完整芯片型号。连接成功后，工作台调用
`target.identify`，读取 `targets`、`dap info`、`adapter driver` 和 `flash banks`，
并展示目标文本、DAP 信息、适配器驱动及原始输出。该结果是连接后的实际探测结果，不能
替代目标预设；若配置错误或目标未上电，识别区域会保留 OpenOCD 的错误输出供排查。

## 7. 常见坑

1. **TCL 输出不稳定**：OpenOCD 输出不是稳定 API。所有解析集中 DAL，禁止散落各处。
2. **`program ... exit` 会关掉进程**：P0 的单命令路径结束后进程退出，之后不能再执行命令——需要 `program` 不带 `exit` 或用 `-c` 保持进程。
3. **`reset` 不总是停在向量表**：Cortex-M `reset` 后默认运行到调试断点或继续运行，行为取决于 `reset_config` 和 target 配置。
4. **首次连接慢**：握手 + flash 探测可能数秒；连接超时必须给足（默认 30s）。
5. **端口冲突**：4444/3333 被占用会启动失败，端口必须可配。
6. **`adapter speed` 单位**：OpenOCD 使用 kHz（2000 = 2MHz），不是 Hz。
7. **libusb/驱动**：Windows 上 ST-Link 需要 WinUSB 驱动，打包时注意运行时库。

## 8. 权威出处

- OpenOCD 官方文档：https://openocd.org/doc/ (pdf/html)
- `openocd -c "help"`（telnet 内 `help` 列出全部命令）
- 源码：`src/target/`、`src/flash/nor/` 的注释比文档新
