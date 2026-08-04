# Flash 烧写知识（M2）

## 1. NOR Flash 物理特性（决定一切约束）

- **擦除以扇区为单位**（sector/block）：擦除后全为 `0xFF`。
- **写入只能把 1 变 0**（位翻转单向）：同一扇区要重写必须先擦除。
- **编程粒度**：通常字/半字/字节（写 0xFF 是 no-op）。
- **擦除/写入慢**：擦除几 ms~几十 ms，写入几十 KB/s~几百 KB/s——超时必须宽容。
- **不可打断**：擦除中掉电/断线会留下坏扇区，所以 `cancel()` 只在扇区边界生效（DEVELOPMENT.md 红级约束）。

## 2. 扇区布局（以 STM32F4 为例）

| Flash | 扇区 | 地址 |
|---|---|---|
| 1MB 主 Flash | 4×16KB + 1×64KB + 7×128KB | `0x08000000` |

- 不同系列差异大：F1 是 1KB/2KB 小扇区，F4 是 16/64/128KB，H7 还有双 bank + OTP。
- **扇区表必须从目标实际读取**（`flash info`），不能硬编码——`FlashInfo` 缓存的来源。
- 考虑 `F0`/`L0` 等低端有 EEPROM 仿真、选项字节等特殊区，模板里声明。

## 3. 烧写流程（FlashController 状态机）

```
解析镜像（ELF/HEX → 段表）        → 校验镜像有效（-3001）
锁定目标（独占 DAL 锁）           → 其他调试操作返回 -2003
擦除涉及扇区（逐扇区）            → 进度 flash.progress("erase")
写入数据段（逐扇区/逐地址）       → 进度 flash.progress("write")
读回校验（逐扇区比对）            → 失败 -3002
复位/运行                        → 完成 flash.done
```

- **P0 单命令路径**：`program <img> verify reset exit`——OpenOCD 内部完成上面全部，代价是无法逐扇区进度。
- **P2 精细路径**：`flash info` 拿扇区表 → `flash write_image <img> <addr> erase`（内部逐扇区）→ `verify_image <img>`，由我们统计进度。

## 4. OpenOCD 的 Flash 算法

- OpenOCD 通过 `target` 的 RAM（工作区）加载**flash 算法**（一段小汇编），在目标本地执行擦/写，而不是逐字节 JTAG 写——这就是为什么 `program` 快且稳。
- 不同厂商的 flash 控制器用不同驱动（`stm32f1x`、`stm32f4x`、`spi` 等），OpenOCD 按目标 cfg 自动选择。
- **QSPI/外部 SPI NOR flash**（H7/L4 等）：`flash write_image` 也可烧外部器件，但需要额外配置（`qspi init`）。

## 5. 校验（Verify）

- 方式一：`verify_image`（OpenOCD 读回比对）。
- 方式二：读回自己比对（RDP `m` 读目标内存 vs 本地段数据）。
- 必要原因：flash 写入偶发位错、地址越界、erase 未生效。
- 错误详情带 `{sector, expected, got}`（错误码 `-3002`）供 AI 直接诊断。

## 6. 镜像格式与基址（FlashOptions 的知识）

| 格式 | 携带地址？ | 需要 baseAddr？ |
|---|---|---|
| ELF | 是（段表） | 否 |
| Intel HEX | 是（记录内地址） | 否 |
| BIN | 否 | **是** |

- 烧写 ELF 时 OpenOCD 用 `e_entry`/LOAD 段地址；HEX 用记录地址。
- BIN 必须显式 `baseAddr`，否则 OpenOCD 不知道放哪。

## 7. 其他烧写路径（IFlashDriver 留缝的动机）

- **Bootloader/DFU**：目标自己通过 UART/USB/CAN 接收固件，**完全不经过 OpenOCD**——这是 `IFlashDriver` 抽象存在的意义（IMPLEMENTATION.md §5）。
- 实现新 `IFlashDriver`（如 `DfuProgrammer`）时：走串口/DFU 协议，接口与 `OpenOcdFlashDriver` 完全一致（`getFlashInfo/program/verify/cancel`）。

## 8. 常见坑

1. **erase 超时**：超大扇区（128KB+）擦除可能几秒，超时给 30s 起。
2. **烧写中掉线 = 损坏扇区**：物理上无法恢复，只能重新烧；所以严格扇区边界 cancel。
3. **选项字节/OTP**：部分器件选项字节区域写入有特殊约束（写保护），别把用户固件烧到那。
4. **写保护**：调试器可能因 flash 保护（RDP 级别）无法连接/擦除——错误信息要能提示"检查读保护"。
5. **`program` 的 `exit` 副作用**：见 openocd.md §7，P0 路径用不带 `exit` 的版本。
6. **镜像重叠扇区**：计算涉及扇区时用段地址范围求并集，避免漏擦。
7. **验证失败重试**：一次校验失败可自动重试一次（写不稳定偶发），仍失败才报 `-3002`。

## 9. 权威出处

- 各 MCU Reference Manual 的 Flash 章节（扇区布局、时序）。
- OpenOCD `src/flash/nor/*.c`（各厂商驱动实现）。
- `STM32` 应用笔记 AN2606（Bootloader/DFU 机制，若做 bootloader 烧写）。
