# OpenOCD 知识（M1 DAL）

## 0. 如果你不熟悉：什么是 OpenOCD？

想象你有一个单片机（STM32），它焊在电路板上，没有键盘鼠标显示器。你怎么让它运行新程序、怎么查看它内部的变量值？你需要一个"翻译官"——它一头连你的电脑（USB），一头连芯片的调试接口（SWD/JTAG 两根线），把"烧写程序、暂停运行、读取内存"这些操作翻译成芯片能理解的电子信号。

**OpenOCD 就是这个翻译官**。它是一个开源软件，支持市面上几十种调试器（ST-Link、J-Link、CMSIS-DAP 等），对外提供两条通信通道：

| 通道 | 端口 | 用途 |
|---|---|---|
| **telnet** | 4444 | 发文本命令：烧写、复位、读寄存器。像聊天一样发一行、收一行 |
| **GDB-RDP** | 3333 | 精细调试：单步、断点、读写内存。用的是二进制协议（不是人类可读的） |

Sixer 的 M1（DAL 层）就是和 OpenOCD 对话的唯一入口。所有其他模块（Flash、Debug、Trace）不直接碰 OpenOCD。

---

## 1. 部署形态

- OpenOCD 本体是一个可执行文件（`openocd.exe`），需要和 `scripts/` 目录一起分发（内含 `interface/`、`target/`、`board/` 的 TCL 配置文件）。
- 启动后不是后台服务：**它是一个前台进程**，阻塞运行，监听两个端口（4444/3333），收到 `shutdown` 命令才退出。
- **版本锁定**：不能随便升级。每次升级 = 显式 release + 用 golden 样本回归测试。

## 2. 启动命令

```bash
# 典型启动：指定调试器 + 目标芯片
openocd -f interface/stlink.cfg -f target/stm32f4x.cfg

# 带额外参数
openocd -f interface/jlink.cfg -f target/stm32f4x.cfg -c "adapter speed 2000"
```

参数解释：

| 参数 | 含义 |
|---|---|
| `-f interface/xxx.cfg` | 用什么调试器（ST-Link / J-Link / CMSIS-DAP） |
| `-f target/xxx.cfg` | 目标芯片型号（STM32F4 / GD32 / nRF52…） |
| `-f board/xxx.cfg` | （可选）开发板级配置，内含接口+目标引用 |
| `-c "命令"` | 注入任意 TCL 命令，可在启动时额外配置 |

配置本质上是 TCL 脚本从上往下执行。`init` 之前是配置阶段，之后是运行阶段。

## 3. telnet 命令通道（端口 4444）

### 3.1 通信方式

- **明文 TCP 连接**，行分隔。发一行命令 → 等 OpenOCD 回复一行或多行。
- 回复末尾可能有提示符 `>`（也可能没有，取决于命令）。
- 文本解析是**全项目最大风险**——OpenOCD 的输出不是 API，不同版本、不同目标可能略有不同。所有解析必须集中在 DAL 里，并用 golden 样本验证。

### 3.2 核心命令速查

#### 目标控制

| 命令 | 作用 | 典型回复 |
|---|---|---|
| `targets` | 列出所有目标芯片 | `TargetName Type Endian TapName State` |
| `halt` | 暂停芯片运行 | `target halted due to debug-request, current mode: Thread` |
| `resume` | 继续运行 | （无输出，芯片开始跑） |
| `reset` | 复位芯片 | 芯片重新从向量表启动 |
| `reset halt` | 复位后立即停在第一条指令 | 复位 + halt 的组合 |
| `step` | 单步执行一条指令 | `target halted due to single-step` |
| `reg` | 列出所有寄存器 | 每行 `(name) value (type)` |
| `reg pc` | 读单个寄存器 | `pc (32/64) 0x08001234` |
| `reg r0 0x1234` | 写寄存器 | （无输出） |

#### 内存读写

| 命令 | 含义 |
|---|---|
| `mdw <addr> [count]` | 按 32 位读内存（Memory Display Word） |
| `mdb <addr>` | 按 8 位读（Memory Display Byte） |
| `mdh <addr>` | 按 16 位读（Memory Display Halfword） |
| `mww <addr> <val>` | 按 32 位写内存（Memory Write Word） |

#### Flash（M2 烧写用）

| 命令 | 作用 |
|---|---|
| `flash banks` | 列出 flash 区域 |
| `flash info <bank号>` | 显示扇区表（每个扇区的地址、大小、保护状态） |
| `program <文件> verify reset exit` | **一条命令完成烧写**：擦除→写入→校验→复位→退出。P0 首选 |
| `flash write_image <文件> <地址> erase` | 只擦除+写入，不校验。P2 精细控制用 |
| `verify_image <文件>` | 读回目标 flash 与本地文件比对 |

#### Trace（M4，S7 阶段）

| 命令 | 作用 |
|---|---|
| `trace config swo <频率>` | 配置 SWO 输出频率 |
| `trace start` / `trace stop` | 启停 trace |
| `itm port 0 on` | 使能 ITM stimulus 端口 0（通常映射 printf） |

## 4. 进程管理（对应 OpenOcdProcess）

Sixer 中的 `OpenOcdProcess` 类负责 OpenOCD 进程的完整生命周期：

- **启动探测**：启动后轮询 TCP 端口（默认 4444）能否连上。连上 = 就绪，超时 = 失败。
- **优雅退出**：先尝试发 `shutdown`，等进程自行退出；超时则强杀（`TerminateProcess`）。
- **崩溃检测**：独立 watchdog 线程阻塞等待进程句柄，进程异常退出 → 触发 `ProbeLost` 事件。
- **一个目标 = 一个进程**：多目标调试时，每个目标启动一个独立的 OpenOCD 实例，配不同端口。

## 5. 调试器探针

| 探针 | 接口 cfg | 说明 |
|---|---|---|
| ST-Link | `interface/stlink.cfg` | STM32 开发板自带，最常见、最便宜 |
| J-Link | `interface/jlink.cfg` | SEGGER 出品，速度快但需要额外驱动 |
| CMSIS-DAP | `interface/cmsis-dap.cfg` | ARM 标准，很多第三方调试器用 |

- **SWD**（两线：SWDIO + SWCLK）是 Cortex-M 主流连接方式，比 JTAG（四线）省引脚。
- `adapter speed`（kHz）：越高越快，但太高会导致通信不稳。默认 2000kHz = 2MHz，出问题时先降速排查。

## 6. 常见坑

1. **OpenOCD 输出不稳定**：输出格式没有 API 保证。所有解析集中在 DAL 层，用 golden 样本防退化。
2. **`program ... exit` 会关进程**：P0 的单命令路径执行完 OpenOCD 就退了。如果要持续操作，用不带 `exit` 的版本。
3. **`reset` 不总是停在向量表**：取决于 `reset_config` 和目标配置。有的配置是"复位后直接跑"。
4. **首次连接慢**：握手 + flash 探测可以要几秒。连接超时一定要给够（默认 30 秒）。
5. **端口冲突**：4444/3333 被占用 → 启动失败。所以端口必须可配，`TargetConfig` 里暴露了这两个字段。
6. **Windows 驱动**：ST-Link 在 Windows 上需要 WinUSB 驱动（用 Zadig 工具安装），不是默认的 ST 官方驱动。
7. **adapter speed 单位是 kHz**：2000 = 2MHz，不是 Hz。

## 7. 权威出处

- OpenOCD 官方文档：https://openocd.org/doc/
- telnet 内 `help` 命令列出全部可用命令
- 源码：`src/target/`、`src/flash/nor/` 的注释经常比文档新
