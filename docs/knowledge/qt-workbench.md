# Qt 工作台知识（M6 GUI，Phase 4）

GUI 是一个 JSON-RPC 客户端，用 Qt Widgets 构建 Keil 式工作台。**纪律：GUI 只连服务，零核心耦合。**

## 1. 总体结构

```
Qt 应用（一个 QMainWindow）
├── 服务连接管理器（JSON-RPC over WebSocket）
├── 工程树 dock（QTreeView + ProjectModel）
├── 中央区：QScintilla 编辑器 / 反汇编视图（QSplitter）
├── 寄存器 dock（QTableView + RegBankModel）
├── 内存 dock（QTableView，十六进制/ASCII 渲染）
├── Watch dock（表达式 → mem.read）
├── 断点 dock（QTableView + BpModel）
├── Trace dock（QTextEdit 滚动 + 事件时间线）
└── Profile dock（火焰图/表格）
```

## 2. 关键技术

### 2.1 Dock 布局（Keil 式停靠窗）

- `QDockWidget` + `addDockWidget`（左/右/底），`QDockWidget::setFeatures` 控制可关/可拖。
- `QSplitter` 划分中央区（编辑/反汇编）。状态保存：`saveState()/restoreState()` 存 dock 布局。

### 2.2 Model/View（寄存器/内存/断点的数据刷新）

- 用 `QAbstractTableModel` 子类，`data()`/`rowCount()`/`columnCount()`。
- **高刷新节流**：halt 时寄存器全量刷新频率高，用定时器合并（如 50ms 一次），避免每帧 RPC。
- 内存视图：读一次 `mem.read(addr, page)`，本地缓存分页。

### 2.3 编辑器（QScintilla）

- QScintilla 是 Scintilla 的 Qt 封装，比 QPlainTextEdit 有词法高亮/行号/书签。
- 断点标记：用 margin 图标（bookmark/marker），点击 margin 加断点。
- 源码/反汇编同步：点反汇编行 → `resolveLine` 反查源码；点源码行 → 高亮反汇编。

### 2.4 线程与事件循环（不阻塞 UI）

- **禁止在 UI 线程做 RPC**。网络在 `QThread`/`QtConcurrent`，或直接用异步 API（WebSocket 天然异步）。
- 结果回到 UI 线程：**信号/槽**跨线程自动队列投递（`queued connection`）。
- 高频事件（trace 流）用 `queued` + 批量合并，避免信号风暴。

### 2.5 服务连接

- WebSocket：Qt WebSockets 模块（`QWebSocket`）。
- 协议遵循 json-rpc.md：订阅 `rpc.subscribe`，收 `notify` 刷新界面。
- 重连：断线自动重连 + 重新订阅 + `target.status` 全量兜底。

## 3. 部署

- Windows：`windeployqt.exe <app.exe>` 收集 Qt DLL/插件（platforms/、styles/ 等）。
- 需要随包带：`sixer-core.exe`、OpenOCD、`mcp/`、`targets/`。
- 打包可用 Qt Installer Framework / MSIX（DEVELOPMENT.md §15）。

## 4. 实现顺序（对应 IMPLEMENTATION.md §10.2）

1. 工程壳 + 连接管理（第一个可演示：连上、显示版本）。
2. 连接/烧写栏 + `flash.progress` 进度条。
3. 调试三窗（寄存器/内存/断点）+ 反汇编。
4. Trace/Profile 面板。

## 5. 常见坑

1. **UI 卡死元凶 = 同步 RPC**：所有 RPC 必须异步，UI 线程绝不阻塞等待设备。
2. **信号风暴**：trace 每包一个 `signal` 会卡 UI；合并批量 + 定时 flush。
3. **跨线程安全**：只经信号/槽投递数据，禁止直接操作 UI 对象。
4. **dock 状态**：忘了 `restoreState` 导致布局每次重置。
5. **QScintilla 许可**：GPL/商业授权，闭源分发需注意（用商业许可或换成 QPlainTextEdit 降级方案）。
6. **HiDPI**：QGuiApplication 启用 `Qt::AA_EnableHighDpiScaling`（Qt6 默认），字体/图标用矢量。

## 6. 权威出处

- Qt Widgets 文档（QMainWindow/QDockWidget/QAbstractTableModel）。
- QScintilla 文档（qscintilla.com）。
- Qt WebSockets 模块文档。
