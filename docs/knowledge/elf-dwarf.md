# ELF / DWARF / 工具链知识（M3/M7）

## 0. 如果你不熟悉：从源代码到芯片运行，中间发生了什么？

写 C/C++ 代码 → 编译 → **链接成 ELF 文件** → 烧录到芯片 Flash。ELF（Executable and Linkable Format）就是"编译产物的最终形态"——它包含了机器码、符号表（哪个函数在哪）、以及调试信息（哪行 C 代码对应哪条汇编指令）。

```
源代码 (.c/.cpp)
    │
    ▼ 编译器 (gcc/clang)
目标文件 (.o)  ← 每个 .c 文件生成一个 .o
    │
    ▼ 链接器 (ld)
ELF 文件 (.elf)  ← 最终的完整可执行文件
    │
    ├─► objcopy → HEX / BIN（用于烧写）
    └─► 烧录到芯片 Flash
```

Sixer 需要理解 ELF，因为：
- **烧写**：从中提取"哪些数据烧到哪些地址"
- **调试**：从地址反查函数名和源码行号
- **性能分析**：把 PC 直方图翻译成函数名 → 火焰图

---

## 1. ELF 文件结构

一个 ELF 文件可以看作三层信息：

```
┌─ ELF Header ───────────────────────┐
│  入口点地址、端序、32/64 位         │
├─ Program Headers ──────────────────┤
│  "运行视角"：哪些段要加载、加载到哪 │
│  LOAD 段 = 烧录时用到               │
├─ Section Headers ──────────────────┤
│  "链接视角"：各节的名称、地址、大小  │
└────────────────────────────────────┘
```

Sixer 关心的节（Section）：

| 节名 | 内容 | 用途 |
|---|---|---|
| `.text` | 机器码 | 反汇编从这里取指令 |
| `.rodata` | 只读数据（常量字符串等） | 烧写 |
| `.data` | 已初始化的全局变量 | 烧写（含初值） |
| `.bss` | 未初始化的全局变量 | 不需要烧（全 0，运行时清零） |
| `.symtab` | 符号表：函数名、地址、大小 | `functionAt(addr)` 查函数名 |
| `.debug_line` | 地址 ↔ 源码行映射 | `resolveLine(addr)` → `{file, line}` |
| `.debug_info` | 变量类型、作用域（深层调试） | 首版不碰 |

---

## 2. 符号表（`.symtab`）

符号表是一个"地址 → 名字"的映射。每个条目包含：

- `st_value`：符号的地址。函数符号的值就是函数的入口地址
- `st_size`：符号的大小。对函数来说就是函数体长度
- `st_info`：类型。`STT_FUNC`（bit4-7 = 2）= 函数
- `st_name`：名字在 `.strtab` 节中的偏移

**查找"某个地址属于哪个函数"**：在函数符号中二分查找，找满足 `st_value <= addr < st_value + st_size` 的符号。

**⚠️ Thumb 符号**：ARM Cortex-M 的函数符号最低位可能为 1（Thumb 模式标记）。查表前清掉 bit0。

---

## 3. `.debug_line`（自研 DWARF 的核心）

这是实现"源码级调试"的关键。给定一个地址（比如 pc = `0x08001234`），`.debug_line` 能告诉你这个地址对应的**源文件和行号**。

### 3.1 行号程序的原理

`.debug_line` 不存一个巨大的"地址→行号"表。它存的是一个**压缩的字节码状态机**。状态机有几个寄存器：

```
address ← 当前地址（从 0 开始，随 set_address 跳跃）
file    ← 当前文件
line    ← 当前行号
```

解释器逐条执行操作码（opcode），每次遇到"提交"指令就把当前 `(address, file, line)` 记录为一行。

### 3.2 关键操作码

| 操作码 | 含义 |
|---|---|
| `DW_LNS_copy` (0x01) | 提交当前状态为一行 |
| `DW_LNS_advance_pc` | address += delta |
| `DW_LNS_advance_line` | line += delta (可能是负数) |
| `DW_LNS_set_file` | 切换当前文件 |
| `DW_LNE_end_sequence` (0x01) | 序列结束（函数边界），address 跳到新序列 |
| `DW_LNE_set_address` (0x02) | 直接设置 address |
| 特殊 opcode | `advance_line + advance_pc` 的一步组合——压缩的关键 |

### 3.3 查找算法

1. 解析完整行表，生成 `(addr_start, addr_end, file, line)` 的排序数组
2. `resolveLine(addr)`：二分查找 `addr_start <= addr < addr_end`
3. 落在空洞里（函数序言、数据区）→ 返回 invalid

### 3.4 LEB128 编码

`.debug_line` 大量使用 **LEB128**（Little Endian Base 128）变长编码，这是最容易写错的点。

```
原理：每字节低 7 位是数据，最高位是"还有下一字节"的标志。
例如 624485 编码为：
  ┌────┬────┬────┐
  │E5  │8E  │26  │
  │1_1100101│1_0001110│0_0100110│
  │  有下字节 │ 有下字节 │ 最后一字节│
  数据：1100101 0001110 0100110 = 624485
```

U-LEB128 存无符号数，S-LEB128 存有符号数（用符号扩展）。

### 3.5 首版实现范围

- ✅ 解析文件表、行状态机、`end_sequence`、`set_address`、特殊 opcode。约 1000 行。
- ❌ 不碰 `.debug_info`（变量类型）、`.debug_ranges`、`.debug_loc`（局部变量定位）

---

## 4. objcopy：ELF → 烧录用格式

```bash
# → Intel HEX（带地址记录）
arm-none-eabi-objcopy -O ihex firmware.elf firmware.hex

# → 原始二进制（需要 baseAddr，且去掉 .bss）
arm-none-eabi-objcopy -O binary -R .bss firmware.elf firmware.bin

# → 只提取代码段
arm-none-eabi-objcopy -j .text -O binary firmware.elf text.bin
```

| 格式 | 烧写要 baseAddr？ | 适用于 |
|---|---|---|
| ELF | 否（自带段地址） | OpenOCD `program` 直接吃 |
| HEX | 否（记录内带地址） | 通用烧录工具 |
| BIN | **是** | 最小体积、自定义 Bootloader |

---

## 5. arm-none-eabi 工具链

| 工具 | 用途 |
|---|---|
| `arm-none-eabi-gcc` | C/C++ 编译器。`-mcpu=cortex-m4 -mthumb -g3` 启用完整调试信息 |
| `arm-none-eabi-objcopy` | ELF → HEX/BIN 格式转换 |
| `arm-none-eabi-readelf` | 人肉查看 ELF 内部（`-s` 看符号表，`-wL` 看行表） |
| `arm-none-eabi-objdump` | 反汇编 ELF |
| `arm-none-eabi-size` | 各段大小报告 |

`-g3` 编译选项最关键——不加它，ELF 里没有 `.debug_line`，源码级定位就无从谈起。

---

## 6. 常见坑

1. **LEB128 编解码**：最容易出错。写完用 `readelf -wL` 和已知 ELF 做对比验证。
2. **DWARF 版本差异**：v4 vs v5 的行表头字段不同。首版锁定 DWARF v4（gcc 默认）。
3. **符号地址 bit0 = 1**：Thumb 函数符号最低位清掉再进二分。
4. **`end_sequence` 后地址跳跃**：二分时要按序列段处理，不能假设地址连续。
5. **BIN 不含地址信息**：烧 BIN 必须额外指定 `baseAddr`。
6. **`.bss` 不需要烧**：全 0 初始化的变量运行时刻归零就行，烧进去占空间。

## 7. 权威出处

- DWARF 规范 §6.2 Line Number Information（dwarfstd.org）
- ELF 规范（man elf）
- `readelf -wL yourfile.elf` — 直接看行表解析结果，用来验证自研解析器
