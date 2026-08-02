# ELF / DWARF / 工具链知识（M3/M7）

源码级调试、反汇编符号化、镜像格式转换都依赖对 ELF 与 DWARF 的理解。

## 1. ELF 结构（可执行文件）

```
ELF Header        → e_entry（入口点）、e_shoff、e_phoff、端序、位宽
Program Headers   → 加载段（LOAD）：虚拟地址、文件偏移、flags R/W/X（运行时可执行）
Section Headers   → 各节：名称、地址、大小、标志（链接视图）
```

本项目关心的节：

| 节 | 用途 |
|---|---|
| `.text` | 代码 |
| `.rodata` / `.data` / `.bss` | 只读数据 / 初值数据 / 零初始化 |
| `.symtab` | 符号表：`STT_FUNC` 函数符号（`st_value`=地址, `st_size`=大小） |
| `.strtab` | 符号名字符串 |
| `.debug_line` | 地址↔源码行映射（DWARF） |
| `.debug_info` / `.debug_abbrev` | 类型/变量信息（深度源码级才需要） |

关键点：
- **链接视图 vs 运行视图**：`program header` 决定烧录地址（flash 地址），`section header` 决定链接符号地址。烧录用 LOAD 段。
- **Thumb 符号最低位**：函数符号的 `st_value` 可能带 bit0（Thumb 标志），解析地址时清掉。

## 2. `.debug_line`（自研轻量 DWARF 的核心）

目标：给定地址 → `(file, line)`。只需要解析 `.debug_line`，**不碰 `.debug_info`**（那是类型/变量级）。

### 2.1 行程序（Line Number Program）

是一个字节码状态机，逐个"行表项"执行：

- **头部**：`unit_length`、`version`、`header_length`、`min_instruction_length`、`max_ops_per_insn`、`default_is_stmt`、`line_base`、`line_range`、`opcode_base`、`standard_opcode_lengths[]`、`include_directories[]`、`file_names[]`。
- **标准操作码（DW_LNS）**：
  | opcode | 作用 |
  |---|---|
  | `DW_LNS_copy` (0x01) | 提交当前状态为一行 |
  | `DW_LNS_advance_pc` (0x02, uleb) | pc += delta |
  | `DW_LNS_advance_line` (0x03, sleb) | line += delta |
  | `DW_LNS_set_file` (0x04, uleb) | 切换文件 |
  | `DW_LNS_const_add_pc` (0x08) | 快速加 pc |
  | `DW_LNS_fixed_advance_pc` (0x09, 2字节) | 固定步进 pc |
  | `DW_LNS_set_prologue_end` (0x10) | 标记函数序言结束（用于断点跳过序言） |
- **扩展操作码（DW_LNE，0x00 + len + sub-opcode）**：
  | sub | 作用 |
  |---|---|
  | `DW_LNE_end_sequence` (0x01) | 行序列结束（函数边界），**必须处理** |
  | `DW_LNE_set_address` (0x02) | 直接设置地址（通常位于每段开头） |
- **特殊操作码**（`opcode >= opcode_base`）：一行内组合推进 line 和 pc，是压缩的核心——`advance_line = line_base + (opcode - opcode_base) % line_range`，`advance_pc = (opcode - opcode_base) / line_range * min_instruction_length`。

### 2.2 查找算法

- 解析出行表为 `(addr_start, addr_end, file, line)` 排序数组。
- `resolveLine(addr)`：二分查找包含该地址的区间。`addr < start`（序言/数据）返回 invalid。
- 断点定位：落在区间内即可设断点；序言用 `prologue_end` 标记跳过。

### 2.3 轻量实现范围

- 只需：文件表、行状态机、`end_sequence`/`set_address`/特殊 opcode。约 1000–2000 行。
- 不需要：`.debug_info`（变量、类型）、`.debug_ranges`、`.debug_loc`（局部变量定位，深度源码级才要）。

## 3. 符号表（`.symtab`）

- 函数符号：`st_info` 的 type = `STT_FUNC`，`st_shndx` = 所在节。
- `functionAt(addr)`：在函数符号里二分（`st_value <= addr < st_value+st_size`）。
- 用 `readelf -s` 快速人肉核对。

## 4. objcopy（镜像格式转换，M7/烧写辅助）

```bash
# ELF → HEX（烧录用）
arm-none-eabi-objcopy -O ihex firmware.elf firmware.hex
# ELF → 原始二进制（需指定加载地址；去掉 .bss 等）
arm-none-eabi-objcopy -O binary -R .bss -R .data? firmware.elf firmware.bin
# 只提取某个节
arm-none-eabi-objcopy -j .text -O binary ...
```

- HEX（Intel HEX）带地址记录，烧写不用额外地址；BIN 是裸字节，必须知道基址。
- OpenOCD `program`/`flash write_image` 可直接吃 ELF（自解析段表），BIN 需要 `baseAddr`（FlashOptions.baseAddr）。

## 5. arm-none-eabi 工具链（M7 ToolchainDetector）

| 工具 | 用途 |
|---|---|
| `arm-none-eabi-gcc` | 编译（`-mcpu=cortex-m4 -mthumb -O2 -g3`） |
| `arm-none-eabi-objcopy` | 格式转换 |
| `arm-none-eabi-readelf` / `objdump` | 人肉检查 ELF/反汇编 |
| `arm-none-eabi-size` | 体积报告 |

- 探测：`--version` 解析版本；`-g3` 保证含 `.debug_line`。
- CMake 集成：`CMAKE_SYSTEM_NAME=Generic` + 工具链文件（`arm-none-eabi-gcc` 的 bare-metal 场景不能用默认工具链）。

## 6. 常见坑

1. **LEB128**：`.debug_line` 大量使用无符号/有符号 LEB128，必须实现（变长编码，高位继续位）。这是最容易写错的点。
2. **`version` 差异**：DWARF2–5 行表头字段略有差异（如 v5 目录/文件表换格式），首版锁定 v4（gcc 默认）。
3. **符号地址 bit0**：Thumb 函数符号最低位可能是 1，清掉再进二分。
4. **`.debug_line` 的 `end_sequence` 之后地址不连续**：二分时要按序列段处理，否则地址落在空洞里。
5. **地址范围用 [start, end)** 半开区间，避免重叠区间误判。
6. **objcopy 对 `.data` 的处理**：烧写通常只要 `.text`+`.rodata`+`.data`（含初值）；`.bss` 无初值不需烧。

## 7. 权威出处

- DWARF 规范（dwarfstd.org）第 6.2 节 Line Number Information。
- ELF 规范（`e2a.pdf`，ISO/IEC 23360 或 man elf）。
- `readelf -wL file.elf` 可直接看行表调试输出，验证自研解析器。
