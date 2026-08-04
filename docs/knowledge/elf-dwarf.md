# ELF / DWARF / 工具链知识（M3/M7）

## 0. .elf 文件不只是"编译产物"

你用 Keil 编译机器人项目，出来一个 `.elf` 文件，点 Download 就烧进去了。这个 `.elf` 里面远比"机器码"多得多——它包含了**符号表**（哪个函数在哪个地址）、**调试信息**（哪行 C 代码对应哪条指令），是 Sixer 实现反汇编符号化和源码级调试的原材料。

```
.c/.cpp 源代码
    ↓ 编译器 (arm-none-eabi-gcc)
.o 目标文件（每个 .c 一个 .o）
    ↓ 链接器 (ld)
.elf 文件（完整可执行）
    ├── 机器码 + 数据（烧录用）
    ├── 符号表 .symtab（调试用：函数名↔地址）
    └── 调试信息 .debug_*（源码定位用：地址↔行号）
```

---

## 1. ELF 文件结构

ELF 分三层——可以理解为一个 zip 包，里面有不同类型的"节"：

| 层 | 内容 | 用途 |
|---|---|---|
| ELF Header | 入口点、端序、32/64 位 | 元信息 |
| Program Headers | "运行视角"：哪些 LOAD 段加载到哪些地址 | 烧写用 |
| Section Headers | "链接视角"：各节的名称、地址、大小 | 调试用 |

Sixer 关心的"节"（Section）：

| 节名 | 内容 | Sixer 用在哪 |
|---|---|---|
| `.text` | 机器码 | 反汇编（Capstone 从这里取指令字节） |
| `.rodata` | 只读数据（常量字符串等） | 烧写 |
| `.data` | 已初始化的全局变量 | 烧写（含初值） |
| `.bss` | 未初始化的全局变量 | 不烧（运行时清零，和裸机程序的 `.bss` 一样） |
| `.symtab` | 符号表：函数名、地址、大小 | `functionAt(addr)` → 函数名 |
| `.debug_line` | 地址 ↔ 行号映射 | `resolveLine(addr)` → `{file, line}` |
| `.debug_info` | 变量类型/作用域 | 首版不碰 |

---

## 2. 符号表（`.symtab`）

符号表就是"地址→名字"的字典。每个函数一条：

```
st_value  = 函数的入口地址（如 0x08001234）
st_size   = 函数体大小（字节）
st_info   = 类型（STT_FUNC = 函数）
st_name   = 函数名字（在 .strtab 节里的偏移）
```

**查找"某个地址属于哪个函数"**：所有函数符号按 `st_value` 排序，二分查找满足 `st_value <= addr < st_value + st_size` 的符号。

⚠️ Thumb 函数符号的 `st_value` 最低位可能是 1。二分前清掉 bit0。

---

## 3. `.debug_line` — 地址↔源码行号

这是"源码级调试"的核心。给定一个地址（比如 FLASH 里的 `0x08001234`），`.debug_line` 能告诉你它对应哪个源文件的哪一行。

### 3.1 怎么存的

不是一个大表——是**压缩字节码状态机**。一个解释器逐条执行 opcode，内部维护三个寄存器：

```
address ← 当前地址
file    ← 当前文件
line    ← 当前行号
```

每次遇到 `DW_LNS_copy`（提交指令），就把当前 `(address, file, line)` 记录为一行。

### 3.2 关键操作码

| 操作码 | 含义 |
|---|---|
| `DW_LNS_copy` (0x01) | 提交（记录当前状态为一行） |
| `DW_LNS_advance_pc` | address += delta |
| `DW_LNS_advance_line` | line += delta（可以是负数——行号往回跳） |
| `DW_LNS_set_file` | 切换到另一个源文件 |
| `DW_LNE_end_sequence` (0x01) | 序列结束（函数边界标记），address 跳到新值 |
| `DW_LNE_set_address` (0x02) | 直接设定 address（通常位于一段的开头） |
| 特殊 opcode | 组合的 `advance_line + advance_pc`——压缩关键 |

### 3.3 LEB128 编码

`.debug_line` 大量使用 **LEB128** 变长编码——这是实现中最容易写错的点。

```
原理：每字节低 7 位是数据，bit7=1 表示"下一字节还是我的一部分"
十进制 624485 = 0b100110000111001100101
编码为 3 字节：
  E5        8E        26
  1_1100101 1_0001110 0_0100110
  ↑有下字节 ↑有下字节 ↑最后一字节
```

U-LEB128 存无符号数，S-LEB128 用符号扩展存有符号数。写完用 `readelf -wL your.elf` 验证。

### 3.4 查找算法

1. 解析完整行表 → `(addr_start, addr_end, file, line)` 排序数组
2. `resolveLine(addr)` = 二分查找 `addr_start <= addr < addr_end`
3. 落在空洞（函数序言、数据区）→ invalid

### 3.5 首版范围

- ✅ 解析文件表、行状态机、`end_sequence`/`set_address`/特殊 opcode。约 1000 行。
- ❌ 不碰 `.debug_info`（变量类型）、`.debug_ranges`（地址范围）、`.debug_loc`（局部变量）

---

## 4. objcopy：ELF → 烧录格式

```bash
# → Intel HEX（带地址，你熟悉的烧录格式）
arm-none-eabi-objcopy -O ihex firmware.elf firmware.hex

# → 原始 BIN（裸字节。需要烧录时指定 baseAddr=0x08000000）
arm-none-eabi-objcopy -O binary -R .bss firmware.elf firmware.bin

# → 只提取 .text（代码段）
arm-none-eabi-objcopy -j .text -O binary firmware.elf text.bin
```

---

## 5. arm-none-eabi 工具链

你在 Keil 里用的是 ARMCC（Keil 自带编译器）。这里用的是 GCC 的 ARM 裸机版：

| 工具 | 用途 | 相当于 Keil 的… |
|---|---|---|
| `arm-none-eabi-gcc` | C/C++ 编译器 | ARMCC |
| `arm-none-eabi-objcopy` | 格式转换 | fromelf |
| `arm-none-eabi-readelf -wL` | 看行列映射 | Keil 调试窗口的源码关联 |
| `arm-none-eabi-objdump -d` | 反汇编 | Keil Disassembly 窗口 |
| `arm-none-eabi-size` | 各段体积报告 | Keil Build Output 的 size 信息 |

编译时必须加 `-g3`——否则 `.debug_line` 不生成，源码级定位无从谈起。类似 Keil 的 "Debug Information" 选项要选完整。

---

## 6. 常见坑

1. **LEB128 编解码最容易错**：写完必须用 `readelf -wL` 和已知 ELF 做对比验证。
2. **DWARF v4 vs v5 行表头不同**：首版锁定 v4（gcc 默认）。
3. **符号地址 bit0 = 1**：二分前清掉。
4. **`end_sequence` 后地址不连续**：二分要按序列段处理。
5. **`.bss` 不需要烧**：全零初始化 = 运行时清零，烧进 Flash 浪费空间。

## 7. 权威出处

- DWARF 规范 §6.2 Line Number Information（dwarfstd.org）
- ELF 规范（`man elf`）
- `readelf -wL yourfile.elf` = 验证工具
