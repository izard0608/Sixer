# OpenOCD 知识（M1 DAL）

## 0. 从 Keil 到 OpenOCD

你用 Keil 调试 STM32 时，点击"Debug"按钮，Keil 通过 ST-Link 连接到芯片——这一切是 Keil 内置的驱动完成的，你不需要关心中间发生了什么。

**OpenOCD 就是这个"中间层"的开源替代**。它和你熟悉的调试器驱动做的事完全一样：一头连电脑（USB），一头连芯片的 SWD 接口，把"烧写、暂停、读寄存器"翻译成芯片理解的电子信号。区别在于：

| | Keil | OpenOCD |
|---|---|---|
| 调试器驱动 | 闭源，内置于 IDE | 开源，独立进程 |
| 控制方式 | GUI 按钮 | telnet 文本命令 + GDB-RDP 二进制协议 |
| 脚本化 | 受限 | 完全可脚本化（TCL 语言） |

Sixer 不直接操作 ST-Link——所有对芯片的操作都通过 OpenOCD。M1（DAL 层）就是和 OpenOCD 对话的唯一入口。

---

## 1. 部署形态

- OpenOCD 是一个独立可执行文件（`openocd.exe`），启动后**前台阻塞运行**，监听两个端口：
  - **4444** = telnet（发文本命令，人类可读）
  - **3333** = GDB-RDP（二进制协议，给调试器用，P2 阶段启用）
- 需要和 `scripts/` 目录一起分发（内含 `interface/`、`target/`、`board/` 的 TCL 配置脚本）。
- 收到 `shutdown` 命令才退出。
- **版本锁定**：不能随便升级。每次升级 = 显式 release + golden 样本回归测试。

## 2. 启动命令

```bash
# 典型启动：指定调试器 + 目标芯片（类似 Keil 里选 "ST-Link" + "STM32F407VG"）
openocd -f interface/stlink.cfg -f target/stm32f4x.cfg

# 带额外配置
openocd -f interface/jlink.cfg -f target/stm32f4x.cfg -c "adapter speed 2000"
```

| 参数 | 含义 |
|---|---|
| `-f interface/xxx.cfg` | 用什么调试器：ST-Link / J-Link / CMSIS-DAP（就是你 CubeMX 里选的那个） |
| `-f target/xxx.cfg` | 目标芯片型号：STM32F1/F4/H7、GD32… |
| `-f board/xxx.cfg` | （可选）开发板级，内含接口+目标引用 |
| `-c "命令"` | 注入任意 TCL 命令 |

配置本质上是 TCL 脚本从上往下执行。`init` 前是配置阶段，后是运行阶段——类似 CubeMX 生成初始化代码然后在 `main()` 前执行。

## 3. telnet 命令通道（端口 4444）

### 3.1 通信方式

明文 TCP，发一行命令 → OpenOCD 回复一行或多行。像串口终端——但走网络。

文本解析是 Sixer 的**最大风险点**：OpenOCD 的输出格式不是稳定 API，不同版本、不同目标可能略有差异。所有解析集中在 DAL 层，用 golden 样本（`tests/mocks/openocd/golden/`）做回归测试。

### 3.2 核心命令速查

#### 目标控制（对应 Keil 调试工具栏的按钮）

| 命令 | 作用 | 相当于 Keil 的 |
|---|---|---|
| `halt` | 暂停芯片 | 暂停按钮 ⏸ |
| `resume` | 继续运行 | 运行按钮 ▶ |
| `reset` | 复位芯片 | 复位按钮 |
| `reset halt` | 复位后停在第一条指令 | 复位+暂停（调试常用） |
| `step` | 单步一条指令 | 单步按钮 ⤵ |
| `reg` | 列出全部寄存器 | 寄存器窗口 |
| `reg pc` | 读 PC 寄存器 | — |
| `reg r0 0x42` | 写 r0 = 0x42 | 双击寄存器改值 |

#### 内存读写

| 命令 | 含义 |
|---|---|
| `mdw <addr> [count]` | Memory Display Word，按 32 位读 |
| `mdb <addr>` | 按 8 位读 |
| `mdh <addr>` | 按 16 位读 |
| `mww <addr> <val>` | Memory Write Word，按 32 位写 |

#### Flash（烧写用——就是 Keil "Download" 的底层）

| 命令 | 作用 |
|---|---|
| `flash banks` | 列出 flash 区域（类似 STM32 Reference Manual 里的 flash 表） |
| `flash info <bank号>` | 扇区表：每个扇区地址、大小、保护状态 |
| `program <文件> verify reset exit` | **一键烧写**：擦→写→校验→复位→退出。P0 首选 |
| `flash write_image <文件> <地址> erase` | 只擦+写。P2 精细控制 |
| `verify_image <文件>` | 读回比对 |

## 4. 进程管理（对应 `OpenOcdProcess`）

- **启动探测**：启动后轮询 TCP 端口能否连上。连上=就绪，超时=失败。
- **优雅退出**：先等 2s 自然退出，超时强杀。
- **崩溃检测**：watchdog 线程阻塞等待进程句柄——这是 Keil 里不需要操心的事（IDE 帮你管了进程）。
- **一个目标=一个进程**：多目标调试 = 多个 OpenOCD 实例，各配不同端口。

## 5. 调试器探针

你熟悉的调试器：

| 探针 | 接口 cfg | 说明 |
|---|---|---|
| ST-Link | `interface/stlink.cfg` | 你 STM32 板子上自带的那个 |
| J-Link | `interface/jlink.cfg` | 更贵更快，需要额外驱动 |
| CMSIS-DAP | `interface/cmsis-dap.cfg` | ARM 标准，很多第三方用 |

- **SWD**（两线：SWDIO/SWCLK）是你板子上在用的调试接口。
- `adapter speed`（kHz）：适配器时钟速度，过高通信不稳。默认 2000kHz=2MHz。出问题先降速——和 I2C 降速排查干扰一样的思路。

## 6. 常见坑

1. **OpenOCD 输出不稳定**：格式没有 API 保证。所有解析集中 DAL，golden 样本防退化。
2. **`program ... exit` 会关掉 OpenOCD 进程**：执行完进程退出——需要保持时用不带 `exit` 的版本。
3. **首次连接慢**：握手+flash 探测要几秒。连接超时默认 30s。
4. **端口 4444/3333 被占用**：和其他程序冲突 → 启动失败。所以必须在 `TargetConfig` 里可配。
5. **Windows 上 ST-Link 驱动**：默认 ST 官方驱动不支持 OpenOCD。需要用 Zadig 工具替换为 WinUSB 驱动。
6. **`adapter speed` 单位是 kHz**：2000=2MHz，不是 Hz——容易和 CubeMX 的时钟配置（Hz）搞混。

## 7. 权威出处

- OpenOCD 官方文档：https://openocd.org/doc/
- telnet 内 `help` 列出全部可用命令
- 源码 `src/target/`、`src/flash/nor/` 的注释比文档新
