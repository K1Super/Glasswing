# 全屏与游戏场景灵动岛自动抑制 · 设计方案

> 状态：复审通过（七轮专家评审团逐轮复审，最终全票通过；等待用户确认进入编码阶段）
> 判定模型更新：任务切换会话相关的证据分类、判定模型与状态机契约已由 `docs/immersive-switch-session-design.md` 替代；本文其余部分（可用态、展示仲裁、静默清单、边界与退出流程）继续有效
> 性质：生产级设计方案（先评审，复审通过后方可进入编码）
> 适用范围：灵动岛在自动识别的全屏 / 游戏 / 演示沉浸场景下的整套表现治理
> 硬性约束：不新增任何手动入口、托盘菜单项、快捷键或偏好开关，必须全自动识别

---

## 1. 目标与范围

### 1.1 目标

当主显示器被全屏应用、全屏游戏或系统演示状态占用时，灵动岛自动进入「沉浸抑制」：立即失去全部命中与交互能力、以压缩退场平滑收回、全部灵动岛侧渲染/定时器/钩子/轮询/环境光采样归零；退出沉浸场景后自动按现有标准入场恢复紧凑态。全过程不依赖用户手动开关、游戏白名单或进程名猜测。

### 1.2 验收判据

#### A. 自动门禁（编码阶段必须全部通过）

| 判据 | 标准 |
| --- | --- |
| 构建 | Release 增量构建零警告零错误 |
| 测试 | 既有全量单测用例不减、断言不改弱且全部通过；新增 `immersive_tests` 全部通过 |
| 零手动入口 | 不新增托盘项、设置键、快捷键；抑制状态不写入 `preferences.txt`；单实例唤起在抑制期不改写偏好 |
| 纯逻辑边界 | 判定、迟滞、外壳类匹配、展示仲裁、可用态推导与打开请求决策全部为纯函数/纯状态机，无 Win32 依赖，具备可失败单测 |
| 架构走查 | 依赖单向；探测线程不触碰窗口/App；`OnFrame` 退场路径、OLE 模态重入、数据回调静默清单、退出/关机路径逐项走查通过 |
| 结构门禁 | 新增文件全部位于领域目录且单一职责；未向超载文件堆入新职责 |

#### B. 运行时验收（目标值由常量推导，编码后由用户实机验收；开发阶段按项目约束不运行程序）

| 项 | 标准 |
| --- | --- |
| 进入时延 | 前台切换事件到快照应用目标 ≤ 100ms；几何切换稳定后 ≤ 250ms；快照应用同一消息回合内命中失效；视觉收回 ≤ 200ms（禁用动画即时） |
| 零干扰 | 抑制期窗口真正隐藏：无鼠标命中、无点击拦截、无 8dip 顶端边缘条、无全局鼠标钩子 |
| 零后台开销 | 抑制期灵动岛 7 枚定时器=0、基类设备重试定时器=0、帧循环=0、整面绘制=0、媒体轮询=0、闲置看护=0；屏幕被全屏窗口实际占用时环境光探针暂停并释放 DDA 会话；仅演示模式抑制时 Dock 采样保持正常 |
| 恢复正确 | 前台回桌面后事件路径 600ms + 探测耗时触发恢复（兜底路径最坏 ≤1.6s）；若偏好可见且未退出则标准入场；光标已停顶部时不自动速览 |
| 不闪烁 | 全屏应用互切、Alt+Enter 分辨率切换、瞬时过渡不出现反复显示/隐藏；恢复不重播放弃中的状态 |
| 无误判 | 普通可调整最大化窗口、Electron/自定义标题栏最大化窗口、副屏全屏、桌面/任务栏/外壳窗口、本进程窗口按 4 章规则裁决 |
| 退出安全 | 退出/关机流程不被探测线程阻塞；关机取消后恢复界面；不出现窗口复活、偏好被改写或悬空回调 |

### 1.3 非目标（明确不做）

- 不增加手动「全屏/游戏自动识别」开关、托盘项或名单配置。
- 不调整任务栏（Dock）的可见性行为：Dock 位于桌面层且非 TOPMOST（`src/ui/taskbar/dock/dock_window.cpp:219-225`），不在本次干扰链路内；其共享环境光探针仅在主屏被全屏窗口实际占用（几何/独占全屏）时随方案暂停，演示模式下保持 Dock 采样。
- 不改变灵动岛视觉语言、三态布局、主题令牌与形变动效节奏。
- 不处理锁屏、屏保、快速用户切换（`QUNS_NOT_PRESENT`）与勿扰/静默期（`QUNS_QUIET_TIME`），保持与全屏/游戏抑制互不混淆；`QUNS_NOT_PRESENT` 作为否定门阻止几何规则误触发。
- 不基于进程名、Steam 库、GameConfigStore 游戏列表、DLL 模块扫描做游戏识别（理由见 4.5）。
- 不处理未占用主显示器全屏区域的普通窗口化应用。

---

## 2. 现状与根因（证据）

### 2.1 现状代码证据

| 位置 | 事实 |
| --- | --- |
| `src/ui/island/island_window.cpp:68-70` | 灵动岛以 `WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE` 创建，始终浮于普通与全屏窗口之上 |
| `src/ui/island/island_window.cpp:231-235`、`:387-394`、`:417-427` | 闲置自动隐藏仅按 `dock_hidden_` 上移窗口，保留 8dip 顶端边缘条；需 5s / 12s 才触发 |
| `src/ui/island/island_window_input.cpp:83-103` | 自动隐藏状态下窗口仍可命中；命中测试只排除不可见或 `presence != Shown` |
| `src/ui/island/island_window_input.cpp:497-527`、`:589-617` | 光标触到顶端条即唤出完整壳体；鼠标移动重置闲置并布防 160ms 悬停速览 |
| `src/ui/island/island_window_input.cpp:755-825` | 胶囊/速览期 120ms 指针巡检持续运行，系统漏发离开消息也按真实指针触发速览 |
| `src/ui/island/island_window_drop.cpp:165-185` | `ExternalDragEnter` 强制 `ShowIsland` 并切到展开态，任意拖入顶部都弹出面板 |
| `src/app/app.cpp:821-823`、`:1466-1471` | 单实例唤起 / 托盘点击调用 `SetIslandVisible(true)`（会改写偏好）并 `Expand()`，可直接在全屏上方展开 |
| `src/app/app.cpp:989-1004` | 启动入场无条件展示灵动岛 |
| `src/app/app.cpp:891-921`、`src/ui/island/island_window_data.cpp:55-90` | 媒体、剪贴板、截图变化回调在隐藏/全屏期间仍可能装回定时器、启动帧循环并重绘 |
| `src/app/app.cpp:1061-1069`、`:1082-1091`、`:1151-1173` | 每秒媒体轮询、闲置看护、岛体环境光采样持续执行；自适应探针空闲时仍每 200ms 唤醒 |
| `src/ui/island/island_window_click_away.cpp:47-83` | 面板展开期间安装独立线程低级鼠标钩子；全屏切入时若面板仍展开，钩子不会自动解除 |
| `src/ui/core/window/composited_window.cpp:384-393`、`:484-602` | `Refresh()` 与 `Render()` 不检查窗口可见性；隐藏窗口仍可能执行整面绘制 |
| 全仓库检索 | 不存在 `SHQueryUserNotificationState`、全屏前台几何检测或任何全屏/游戏抑制代码 |

### 2.2 干扰链路归因

1. **悬停与热区触发**：游戏光标到屏幕顶部（FPS 视角、RTS 边缘滚动、菜单）命中常驻胶囊或自动隐藏边缘条，经悬停意图/指针巡检进入速览，点击进一步展开。
2. **窗口抢占输入**：TOPMOST 窗口命中期间点击与滚轮被岛消费；自动隐藏后 8dip 边缘条仍参与命中。
3. **自动弹出源**：外部文件拖入顶部 `ExternalDragEnter` 强制展开；重复启动/托盘唤起 `Expand()`；启动入场无条件显示。
4. **持续浮层与后台活动**：媒体常驻胶囊覆盖游戏顶部；媒体变化装回定时器与轮播帧；全局按压钩子残留；环境光探针以 DDA 读取屏幕并持有复制会话；媒体轮询与闲置看护持续运行。
5. **缺少状态感知**：Windows 的 QUNS 状态与前台窗口几何未被消费，沉浸状态未纳入灵动岛生命周期仲裁。

---

## 3. 设计原则

1. **单一事实源**：平台探测器独占采集系统事实并输出不可变快照；界面层只消费快照。
2. **高精度自动识别**：只采用系统权威信号（QUNS + 前台窗口几何 + 所有者链 + 专用外壳类表）；无手动纠偏入口时禁止低置信猜测。
3. **立即隔离干扰，平滑收回视觉**：进入瞬间先令命中与交互失效，再压缩退场收回；退场期间持续登记重绘保证淡出与滑动完整。
4. **全链路静默**：停帧、停定时器、停钩子、停渲染、停轮询、暂停需要暂停的环境光探针并释放 DDA 会话。
5. **状态机闭环**：探测、仲裁、展示、退出全部采用显式状态、代际校验与重新采样，不依赖消息恰好到达。
6. **单向依赖与纯逻辑可测**：判定、迟滞、类匹配、展示仲裁、可用态与打开请求决策均为纯模块；平台采样、应用协调、窗口表现各自单一职责。
7. **与既有体系一致**：主显示器定位、Per-Monitor V2 DPI、顶部入场/退场动效、透明玻璃视觉全部沿用。

---

## 4. 自动识别体系

### 4.1 信号一：系统通知状态（`SHQueryUserNotificationState`）

| QUNS 值 | 系统语义 | 本方案判定 |
| --- | --- | --- |
| `QUNS_RUNNING_D3D_FULL_SCREEN` (3) | 独占模式全屏 D3D 应用运行 | 与前台事实组合正向（见 4.4）：前台主屏候选合格、非普通桌面窗口且覆盖主屏 ≥90% 时正向；副屏独占或前台为主屏小窗/普通窗口时不正向 |
| `QUNS_PRESENTATION_MODE` (4) | 演示设置屏蔽通知与弹窗 | 全局正向（系统级演示状态）；不要求主屏被窗口占用 |
| `QUNS_BUSY` (2) | 全屏应用运行或演示设置 | 不单独正向；由 4.3 全屏几何判定确认目标屏占用 |
| `QUNS_APP` (7) | Windows Store 应用运行 | 不单独正向；UWP 全屏由 4.2/4.3 几何规则覆盖 |
| `QUNS_ACCEPTS_NOTIFICATIONS` (5) | 可自由通知 | 负向 |
| `QUNS_NOT_PRESENT` (1) | 屏保 / 锁屏 / 非活动快速用户切换 | 不可判定门：置 `session_unavailable=true`；不产生正向，也不作为负向推进退出保持；状态机保持当前抑制态（未抑制保持未抑制），阻止几何/演示规则误触发，`session_occluding` 沿用上次值 |
| `QUNS_QUIET_TIME` (6) | 首次登录/升级后的静默期 | 不单独正向；几何/演示规则仍照常判定 |
| 查询失败或未知值 | — | 不单独正向；不设置否定门；仅保留几何判定，限频告警 |

### 4.2 前台候选窗口与排除规则

采集对象为前台根窗口及其所有者链（最多向上 4 层）：

- 主候选：`GetAncestor(GetForegroundWindow(), GA_ROOT)`。
- 所有者候选：主候选的 `GW_OWNER` 链逐级向上最多 4 个根所有者；用于覆盖全屏应用上的同进程 owned 对话框、覆盖层或小弹窗。
- 任一候选满足全屏几何条件即视为前台全屏占用；均不满足时按负向处理。

**专用外壳排除类**：纯函数 `IsImmersiveShellChromeClass(std::wstring_view)` 位于 `immersive_classifier`（可单测），**不复用** `IsShellUiWindowClass`：

- 排除：`Progman`、`WorkerW`、`Shell_TrayWnd`、`Shell_SecondaryTrayWnd`、`MultitaskingViewFrame`、`ForegroundStaging`、`TaskListThumbnailWnd`、`TaskListOverlayWnd`、`XamlExplorerHostIslandWindow`、`Shell_InputSwitchTopLevelWindow`、`MSCTFIME UI`、`IME`、`Default IME`、`tooltips_class32`、`#32768`。
- **不排除** `Windows.UI.Core.CoreWindow` 与 `ApplicationFrameWindow`：它们可能是 UWP 应用、UWP 全屏游戏或全屏视频的根/宿主窗口。

单候选排除条件（满足任一即该候选不视为全屏）：

- 窗口为空、不可见、最小化、被 DWM cloak（`DWMWA_CLOAKED != 0`）。
- 属于本进程（`GetWindowThreadProcessId` 等于当前进程）。
- 窗口类名命中上述专用外壳排除类。
- 无有效矩形（宽或高 ≤ 0）。
- 普通可调整最大化窗口：`IsZoomed(hwnd) == TRUE` 且具备可调整边框（`(style & WS_THICKFRAME) == WS_THICKFRAME`）。不要求同时带 `WS_CAPTION`，从而覆盖 Electron/VS Code 等无系统标题栏的自定义标题栏最大化窗口；无边框全屏、F11、UWP 全屏、无 `WS_THICKFRAME` 的弹出式全屏仍按全屏判断。

另定义 `standard_decorated = has_caption && resizable_frame`，仅用于 4.4 的 D3D 分支排除普通桌面窗口。

### 4.3 信号二：全屏几何判定

1. 取可见外框：优先 `DwmGetWindowAttribute(DWMWA_EXTENDED_FRAME_BOUNDS)`，失败回退 `GetWindowRect`。
2. 取灵动岛所在显示器（当前产品为主显示器 `MonitorFromPoint({0,0}, MONITOR_DEFAULTTOPRIMARY)`）的 `rcMonitor`；目标矩形必须有效（宽高 > 0）。
3. 可见外框在左/上/右/下四个方向覆盖目标显示器矩形，容差 2 物理像素（吸收无边框全屏与 DWM 边界取整差异）。
4. 探测线程显式设置 `PER_MONITOR_AWARE_V2`，全程物理像素，不混用 DIP。

覆盖场景：独占全屏（几何兜底）、无边框全屏游戏、F11 浏览器全屏、全屏视频播放器、幻灯片放映、跨多屏覆盖主显示器的窗口、全屏应用之上的 owned 对话框/覆盖层。

### 4.4 组合判定（无短路全量求值）

```text
session_unavailable = quns_ok && quns == QUNS_NOT_PRESENT
foreground_fullscreen = target_valid && (
    (primary.valid && eligible(primary) && covers(primary.frame, target_monitor, 2px)) ||
    (任一 owner 候选 valid && eligible(owner) && covers(owner.frame, target_monitor, 2px)))
presentation = quns_ok && quns == QUNS_PRESENTATION_MODE
d3d = quns_ok && quns == QUNS_RUNNING_D3D_FULL_SCREEN
      && target_valid && primary.valid && eligible(primary)
      && foreground.on_target_monitor
      && !standard_decorated(primary)
      && !(primary.maximized && primary.resizable_frame)
      && covers_at_least(primary.frame, target_monitor, 0.90)
raw_suppressed = !session_unavailable &&
                 (foreground_fullscreen || presentation || d3d)
session_occluding = !session_unavailable && (foreground_fullscreen || d3d)

reason_mask：
  GeometricFullscreen  ← !session_unavailable && foreground_fullscreen
  PresentationMode     ← !session_unavailable && presentation
  D3dFullscreen        ← !session_unavailable && d3d
```

- `session_unavailable` 时判定结果为不可判定：`raw_suppressed=false`、原因位为 0，状态机不进入也不退出（保持原抑制态），探针保留上一次 `session_occluding`；解锁/恢复后下一次采样重新判定。
- `session_occluding` 表示「主屏当前被全屏窗口/独占游戏实际占用」（不含演示模式），由每次采样的实时 verdict 计算，独立于迟滞状态机冻结的原因位，用于环境光探针暂停分流。

- `eligible(surface)` = `surface.valid && surface.visible && !surface.minimized && !surface.cloaked && !surface.shell_window && !surface.own_process && !(surface.maximized && surface.resizable_frame)`。
- `covers_at_least(frame, target, 0.90)`：可见外框与目标矩形的交集宽 ≥ 目标宽 90% 且交集高 ≥ 目标高 90%，用于独占 D3D 切换/缩放边缘时的放宽兜底；小窗与普通桌面窗口不会满足。
- `QUNS_BUSY` 不产生独立原因位，仅 `foreground_fullscreen` 生效；`QUNS_APP` 全屏由几何生效。
- 副屏全屏：几何只比较目标显示器；`d3d` 要求前台候选合格、位于目标显示器、非普通桌面窗口且覆盖主屏 ≥90%，因此「副屏独占游戏 + 主屏普通窗口/小窗/桌面」不触发。
- 多原因命中时原因位全部置位；结果只用于日志与单测，不参与界面分支。

### 4.5 为何不采用低精度信号

| 备选信号 | 否决理由 |
| --- | --- |
| Windows「游戏模式」设置 `AutoGameModeEnabled` | 文档确认它只是「设置 → 游戏 → 游戏模式」偏好（Microsoft Windows 11 设置注册表参考），不代表当前有游戏运行；单独使用会把任意前台应用判为沉浸 |
| `GameConfigStore\Children` 游戏列表 | 覆盖不全（本机 106 条仅 4 条带可执行路径）、条目永不过期、会混入非游戏应用（如编辑器），无手动纠偏入口时误判不可恢复 |
| 进程名 / 启动器白名单 | 维护成本高、改名与移植即失效，违反不写死名单原则 |
| 模块扫描 `d3d11.dll` / `dxgi.dll` | 浏览器、即时通讯、系统外壳均加载，无法区分游戏 |
| `Windows.Gaming.UI.GameMonitor` | 自 Windows 10 1809 起已从公开 API 移除，原语义是 TruePlay 防作弊监控而非游戏运行状态 |
| 纯 QUNS 判定 | 多显示器与最大化窗口粒度不足，必须由几何与前台位置补齐 |

### 4.6 事件驱动与采样节奏

**界面线程**只做消息消费与状态应用；**WinEvent 钩子与探测采样全部在探测工作线程**：

| 触发源 | 所在线程 | 行为 |
| --- | --- | --- |
| 现有 `ForegroundEventProc` → `kForegroundChanged` | UI 线程 | 现有逻辑外追加 `guard_->RequestProbe()`（唤醒工作线程立即采样，冗余最快路径） |
| 探测器自装 `EVENT_SYSTEM_FOREGROUND` | 探测工作线程 | 回调仅置位，不依赖 App 钩子安装是否成功 |
| 探测器自装 `EVENT_OBJECT_LOCATIONCHANGE` | 探测工作线程 | 回调只校验 `object_id == OBJID_WINDOW && child_id == 0 && hwnd ∈ 缓存的前台候选链路 HWND 集合` 并置位，不调用任何窗口查询；连续事件按 100ms 节流合并（峰值 ≤10Hz），最后一次事件后 100ms 复核 |
| 探测器自装 `EVENT_OBJECT_SHOW / HIDE / CLOAKED / UNCLOAKED` | 探测工作线程 | 同一 HWND 集合过滤 + 置位，捕捉无前台变化的显隐与虚拟桌面 cloak |
| 现有 `kCatalogInvalidated` 生命周期分支 | UI 线程 | 追加 `guard_->RequestProbe()`（冗余兜底） |
| `WM_DISPLAYCHANGE` / `WM_SETTINGCHANGE` | UI 线程 | `WM_DISPLAYCHANGE` 与 `WM_SETTINGCHANGE` 中 `area` 为 `WorkArea`/`Display` 时调用 `guard_->NotifyDisplayConfigurationChanged()`：经 100ms 节流合并后请求探测并重置退出保持计时（若处于抑制）；`area == nullptr` 或无关设置广播（如颜色、辅助功能、输入法等）不触发探测、不重置保持 |
| 探测线程内部 | 探测工作线程 | 前台/几何事件首次立即采样；1Hz 兜底采样；退出保持到期先重新采样再判定；停用/空闲时无限等待不轮询 |

- 前台候选链路 HWND 集合（主候选 + 最多 4 层 owner）在每次采样后缓存并原子发布，回调只做集合比较，不调用 `GetForegroundWindow`/`GetAncestor`。
- 钩子在工作线程以 `WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS` 安装/注销；消息循环使用 `MsgWaitForMultipleObjects(2, {stop_event, wake_event}, FALSE, timeout, QS_ALLINPUT)` + `PeekMessage/DispatchMessage`，确保 OUTOFCONTEXT 回调在本线程分发；每次分发完消息后先检查是否到采样/复核时刻。
- 注册失败记录告警并退化为「App 前台事件 + 1Hz 兜底」；`RequestProbe()` 为线程安全唤醒，不阻塞 UI。
- 峰值采样约束：连续事件期间 ≤10Hz；单次采样全部为 O(1) 窗口属性查询（无枚举、无跨进程阻塞等待）。

### 4.7 迟滞状态机契约

| 项 | 契约 |
| --- | --- |
| 进入 | 首帧 `raw_suppressed = true` 立即进入，零延迟 |
| 退出保持 | 默认 `exit_hold_ms = 600`；连续负向证据满 600ms 才退出 |
| 退出唤醒 | `Update` 返回 `next_wake_ms = exit_since_ms + hold_ms`（0 表示无需唤醒）；工作线程在截止时刻**先重新采样并再次 Update**，确认仍为负向才退出 |
| 再次正向 | 保持期内任意一次正向立即取消退出计时并保持抑制 |
| 平台不可用 | `verdict.session_unavailable` 时状态机不改写抑制态与原因位、不推进退出保持计时（清除退出计时等待下次有效负向）。已抑制则保持抑制且 `next_wake_ms=0`；未抑制则保持未抑制。探针侧同步保留上次 `session_occluding` |
| 显示配置变化 | `RestartExitHold(now_ms)`：若当前处于退出保持期则把 `exit_since_ms` 重置为 `now_ms`，使新的 `next_wake_ms = now_ms + hold_ms`（从调用时刻重新计时满 600ms，不保证在原截止上再叠加）；若当前正向则无操作；不改变抑制态与原因位 |
| 边界语义 | `now < exit_since_ms` 视为时间倒退，将 `exit_since_ms = now` 重新计时，禁止无符号下溢；`hold_ms == 0` 时负向立即退出；`now - exit_since_ms == hold_ms` 视为到期；同一时刻重复调用幂等；`Reset()` 清空全部状态与原因 |
| 原因位 | 状态机原因位在抑制保持期保留进入时值，仅用于界面状态与日志；`session_occluding` 由每次实时判定独立产出并可变化，不冻结；日志仅在抑制/恢复边沿记录 |
| 采样异常 | 查询失败仍生成 `settled = true` 的判定（仅几何）；线程意外退出前发布 `settled=true, suppressed=false` 并通知，避免永久抑制 |

---

## 5. 抑制行为规范

### 5.1 生命周期仲裁与可用态

纯头文件 `src/ui/island/island_presentation.h` 定义可用态、推导与展示仲裁：

```cpp
enum class IslandAvailability { Disabled, Pending, Clear, Suppressed };

constexpr IslandAvailability ResolveIslandAvailability(bool enabled, bool settled,
                                                       bool suppressed) {
    if (!enabled) return IslandAvailability::Disabled;
    if (!settled) return IslandAvailability::Pending;
    return suppressed ? IslandAvailability::Suppressed : IslandAvailability::Clear;
}

constexpr bool IslandPresentationAllowed(bool preference_visible, bool exiting,
                                         bool drag_out_active, IslandAvailability availability) {
    return preference_visible && !exiting && !drag_out_active &&
           availability == IslandAvailability::Clear;
}

// 环境光探针恢复与 Guard 待停用完成的统一门槛：必须基于【最新快照】确认无抑制且无主屏实际占用。
// 暂停可由实时 session_occluding 立即触发；恢复不得被瞬时负向单帧绕过。
constexpr bool CanResumeIslandProbe(bool snapshot_settled, bool snapshot_suppressed,
                                    bool snapshot_session_occluding) {
    return snapshot_settled && !snapshot_suppressed && !snapshot_session_occluding;
}

enum class IslandOpenAction { Ignore, BeginProbe, AwaitPending, ShowAndExpand };
struct IslandOpenDecision {
    IslandOpenAction action{IslandOpenAction::Ignore};
    bool persist_preference{false};  // 仅 Clear 且偏好隐藏时为 true；其余路径绝不写偏好
};
constexpr IslandOpenDecision DecideIslandOpenRequest(IslandAvailability availability,
                                                     bool preference_visible,
                                                     bool exiting) {
    if (exiting) return {};
    switch (availability) {
        case IslandAvailability::Disabled:
            return {IslandOpenAction::BeginProbe, false};
        case IslandAvailability::Pending:
            return {IslandOpenAction::AwaitPending, false};
        case IslandAvailability::Clear:
            return {IslandOpenAction::ShowAndExpand, !preference_visible};
        case IslandAvailability::Suppressed:
            return {};
    }
    return {};
}
```

| 可用态 | 含义 | 灵动岛窗口 |
| --- | --- | --- |
| `Disabled` | 无需监测（岛偏好隐藏且 Dock 不可见或非自适应）且无待打开探测；若仍处于抑制/占用中则先保持「待停用」直至 `CanResumeIslandProbe` 确认 | 由 `SetIslandVisible(false)` 隐藏并清除抑制标记；探测不采样、不轮询 |
| `Pending` | 已启用，等待首个 `settled` 快照 | 保守禁止展示：`SetImmersiveSuppressed(true)` 置位，绝不闪现 |
| `Clear` | 已确认无沉浸占用 | 允许展示：`SetImmersiveSuppressed(false)`；满足 `IslandPresentationAllowed` 时 `ShowIsland()` |
| `Suppressed` | 已确认沉浸占用 | `SetImmersiveSuppressed(true)` 隐藏并全链路静默；不改写偏好 |

仲裁优先级：**应用退出/系统关机 > 沉浸抑制 > 用户显示偏好 > 正常交互（悬停/展开/自动隐藏）**。
`App::exiting_` 在 `WM_CLOSE`、托盘退出、`PlayExitAndWait`、`WM_QUERYENDSESSION`、`WM_ENDSESSION(TRUE)` 立即置位；`WM_ENDSESSION(FALSE)`（关机取消）复位并恢复界面。

### 5.2 进入抑制的动作序列

1. Guard 将可用态切到 `Pending`/`Suppressed`，同步调用 `island_.SetImmersiveSuppressed(true)`；`ShowIsland()` / `Expand()` / `ExternalDragEnter()` 守卫立即拒绝后续自动展示。
2. 若 `drag_out_active_` 为真（OLE 模态循环重入边界）：`SetImmersiveSuppressed` 只记录目标状态并置 `immersion_deferred_`，不触碰窗口、不停止帧、不调用 `HideIsland`；所有延迟边沿在 `TryBeginDragOut` 模态循环结束后的统一收口处结算。
3. 正常情况调用 `SuspendForImmersive()`，严格按无副作用顺序执行：
   - 置 `immersive_suppressed_ = true`；所有会启帧/装表/发起请求的入口（`SetState`、`HandleTab`、`UpdateCursorHover`、`UpdateTimelineTimer`、`ArmFeedbackTimer`、`PollFileStatus`、`ShowToast`）由 `IsSurfaceActive()`（`visible_ && !immersive_suppressed_ && !drag_out_active_`）短路。
   - 结束形变：`morphing_ = false; to_state_ = Compact;` 避免退场窗口内形变收尾重新装入 `ArmClickAway`、悬停定时器或执行 `Refresh`。
   - 清空悬停与手势状态、清除 Toast、关闭右键菜单、释放捕获、解除空白关闭全局钩子与轮询定时器；先无副作用地恢复拖入页签（直接改 `tab_` 与清空记录，不调用会启动定时器的 `HandleTab`），再清空拖入状态。
   - 若窗口可见或正在入场：调用 `HideIsland(kImmersiveExitTimeScale = 0.45f)`。`visible_` 立即置 false，命中立即失效；退场时间线统一取 `exit_shell_ms`：`EntranceTimeline::Start(Exit)` 与 `Reverse(→Exit)` 均以 `exit_shell_ms`（默认回退 `shell_ms`）× 剩余行程 × `time_scale` 计算（`IslandEntranceSpec.exit_shell_ms = 320`），`Reverse(→Exit)` 内容与壳体时长均乘 `time_scale`；普通退场含壳体延迟 24.75ms 共约 169ms，入场中断反向无延迟最长 144ms；`SlideOut` 时长取退场时间线壳体剩余时长（反向按当前壳体进度同比例缩短），与时间线终点严格对齐；禁用动画时直接 `Hide()`。
   - 若窗口已隐藏：清空状态即可，不播放动画。
   - 显式杀死灵动岛全部 7 枚定时器：`kHoverEnterTimer`、`kHoverLeaveTimer`、`kHoverAuditTimer`、`kClickAwayTimer`、`kTimelineTimer`、`kFeedbackTimer`、`kFilePollTimer`；并调用 `CompositedWindow::CancelDeviceRetry()` 清除基类 `kDeviceRetryTimerId`。
4. 退场期间 `OnFrame` 行为：
   - 先处理 `exit_slide_pending_`：采样 `entrance_` 退场相位，`phases.shell < 0.999f` 时以 `exit_shell_remaining_seconds_`（退场时间线壳体剩余时长，反向按当前壳体进度缩短）调用 `SlideOut(...)` 并清标志。
   - 若 `entrance_.active()`：采样；未完成时登记 `Refresh()` 并返回 `true`（保证内容淡出与壳体延迟阶段逐帧重绘）；`phases.finished` 时调用 `entrance_.Stop()` 并解除退场忙碌标记。
   - 随后若 `!visible_ || immersive_suppressed_`：只允许上述退场分支；只要 `entrance_.active()` 或 `exit_slide_pending_` 仍为真就保持 `Refresh()` 并返回 `true`；退场完成（窗口已隐藏或正在最后滑动帧）后直接返回 `false`。不执行 morph 收尾、hover、logo、tab 过渡、滚动、dock_hidden、toast、marquee 与任何额外刷新。
   - 退场时间线与 `SlideOut` 时长严格对齐（均取 `exit_shell_ms=320ms × time_scale` 的同一剩余行程），时间线在窗口隐藏同帧完成；隐藏后由基类 `AdvanceFrame` 不可见守卫停帧。
5. 应用层随可用态变化暂停灵动岛侧资源：
   - `OnPollTimer` 在可用态非 `Clear` 时跳过媒体轮询与 `TickIdleWatch`。
   - `ApplyRoleTokens` 的延迟门控仅为 `immersive_suppressed_ || drag_out_active_`（**不含 `!visible_`**），延迟时只更新字段并置 `theme_apply_deferred_`，不启动主题过渡帧；恢复展示经 `ResetToCompact → ApplyRoleTokens(false)` 正确应用。
   - 环境光探针按「实时 `session_occluding`」分流（独立于迟滞状态机冻结原因位），并由应用维护 `backdrop_paused_` 状态：
     - 暂停可即时触发：`session_occluding == true` 时调用 `BackdropProbe::SetPaused(true)` 全局暂停并释放 DDA/设备（Dock 同被实际全屏遮挡）。
     - 恢复必须经确认：仅当最新快照满足 `CanResumeIslandProbe(snapshot.settled, snapshot.suppressed, snapshot.session_occluding)`（可用态 `Clear` 确认无抑制且无占用）或进入 `Disabled` 且已无占用时，才调用 `SetPaused(false)`；抑制保持期/Alt+Enter 瞬时负向一律不恢复，避免提前重启 DDA。
     - 仅演示模式抑制（`session_occluding == false`）：探针不暂停，保持运行供 Dock 采样，只过滤岛体请求并丢弃岛体结果。
   - 进入抑制时 App 同步清零自身 `island_scene_` 并向 `IslandWindow` 下发无效场景样本；非 `Clear` 可用态下 `ApplyAppearance` 对岛体环带一律传无效样本、`ApplySceneSamples` 丢弃岛体结果；恢复后仅由 `RequestSceneSample` 获取新鲜样本，新样本到达前使用保守令牌。
   - 快照 `session_occluding` 变化时由 Guard 独立通知应用调用 `SyncBackdropProbe()`（不依赖可用态是否变化）。
   - 记录一次进入日志。

### 5.3 抑制期间全链路静默清单

| 子系统 | 抑制期间行为 |
| --- | --- |
| 窗口可见性 | 退场完成后 `ShowWindow(SW_HIDE)`；无边缘条残留 |
| 命中与输入 | `visible_ == false` 且退场期间 `WM_NCHITTEST` 返回 `HTTRANSPARENT`；各输入处理器前置守卫 |
| 悬停巡检 / 离开采集 / 意图计时 | 停止并复位，不重装 |
| 空白关闭全局鼠标钩子 | `DisarmClickAway` 解除并 join 观察线程 |
| 帧循环与绘制 | 退场完成停帧；`CompositedWindow::Render` 在 `!IsWindowVisible && presence != Appearing` 时直接返回并清 `render_pending_`；`WM_SIZE`/`DPICHANGED`/`DISPLAYCHANGE`/设备重试等路径均不再整面绘制；全部数据入口按 `IsSurfaceActive()` 短路 |
| 定时器 | 5.2 列出的 7 枚灵动岛定时器 + 基类设备重试定时器全部清零；`ScheduleDeviceRetry` 对不可见/抑制窗口跳过布防；`OnTimer` 抑制期直接返回且不重新布防 |
| 媒体轮询与闲置看护 | 可用态非 `Clear` 时跳过；恢复时 `media_.Refresh(true)` |
| 岛体环境光采样 | 不发岛体请求；迟到岛体结果丢弃；`ExpireSceneSamples` / `ApplySceneSamples` 跳过岛体更新；进入抑制清空岛体旧样本；`session_occluding` 为真时全局暂停并释放 DDA，演示模式下 Dock 采样保持 |
| 主题/场景样本 | 仅记录字段并标记延迟；不启主题过渡帧、不重绘 |
| 数据模型 | 剪贴板、截图、暂存、媒体命令结果由各自线程照常维护并持久化；`OnMediaChanged` / `OnCopyCompleted` / `OnScreenshotsChanged` 等始终消费结果与更新索引，但不装定时器、不启帧、不请求缩略图/图标、不显示 Toast、不重绘 |
| 自动弹出入口 | `ShowIsland` / `Expand` / `ExternalDragEnter` 拒绝；`IslandDropTarget` 四个回调返回 `DROPEFFECT_NONE` 并清空缓存；单实例唤起按 5.6 忽略且不改偏好 |
| 设备重试 | 隐藏窗口 `Render` 早退；重试定时器已清除 |

### 5.4 退出抑制恢复规则

1. 状态机连续负向 600ms 到期后先重新采样确认，发布 `settled = true, suppressed = false`；Guard 将可用态置为 `Clear`，调用 `island_.SetImmersiveSuppressed(false)`。
2. 应用回调按 5.6 规则决定展示：仅当 `IslandPresentationAllowed(pref, exiting, drag_out, Clear)` 成立时调用 `ShowIsland()`（标准 450ms 顶部入场，从紧凑态开始，使用已清空场景后的保守令牌，直到新样本到达）；并先执行 `SyncBackdropProbe()` / `UpdateProbeState`、`RequestSceneSample` 与 `media_.Refresh(true)`（恢复顺序中探针恢复可在展示前完成，不阻塞展示）。
3. **恢复悬停守卫**：独立字段 `resume_hover_guard_`（不被 `ResetToCompact` 清除）。在 `ShowIsland` 完成 `ResetToCompact` 与 `ApplyGeometry` 之后、`SlideIn/Show` 之前，按当前光标是否落在岛最终矩形内设置；`OnMouseLeave` 或指针移出窗口时清除。守卫存在期间禁止布防悬停意图与 hover audit 触发速览，必须先离开再进入。
4. `ShowIsland` 相位复位：`ShowIsland` 仅在窗口仍可见且 `entrance_.active() && direction == Exit`（退场动画被打断重唤）时反向接续；若窗口已隐藏（如抑制退场结束后恢复），先 `entrance_.Stop()` 再以标准 `Start(Enter)` 入场，避免残留退场相位导致反向接续。
5. 应用正在退出、系统关机、拖出会话中或偏好隐藏时不展示；若偏好隐藏发生在抑制期间，则先保持监测至屏幕占用解除，再按 5.6 进入 `Disabled`。
6. 场景样本：恢复展示不使用抑制前遗留的旧场景样本；`IslandWindow` 在抑制进入时已清空 `capsule_scene_` / `panel_scene_`，恢复后新样本到达前按无效样本解析保守令牌。

### 5.5 边界与重入

| 场景 | 处理 |
| --- | --- |
| 抑制/恢复/隐藏/关机取消边沿到达时处于 OLE 拖出模态循环 | 所有边沿（抑制、恢复、偏好隐藏、应用退出隐藏、关机强制隐藏、关机取消恢复）只写入待定标志：`immersion_deferred_`、`hide_deferred_*`（含硬隐藏）或 `restore_deferred_`，相反边沿覆盖旧待定；模态循环内不调用 `ShowIsland` / `HideIsland` / `HardHide` / `StartFrames` / `Refresh`；应用层回调亦不展示、不展开。`WM_ENDSESSION(FALSE)` 在模态中仅复位 `exiting_` 并登记 `restore_deferred_`，收口按优先级结算后再展示/启帧（Dock 恢复可即时执行） |
| `TryBeginDragOut` 收尾固定顺序 | 结算待定展示（优先硬隐藏 > 退出隐藏 > 抑制隐藏 > 恢复继续可见）→ 延迟主题仅在最终活跃时 `ApplyRoleTokens(false)`（不启动动画/帧）→ 仅 `IsSurfaceActive()` 时 `Refresh/StartFrames`、指针重采样与悬停恢复 → `Toast` 仅在活跃时呈现；`finalize_move` 始终提交，数据回照明细与 UI 活跃度解耦 |
| 抑制到达时正处于外部拖入 | 清空拖入状态、直接恢复原页签、拒绝后续 DragOver/Drop，不加入暂存 |
| 抑制到达时面板展开、菜单打开、空白关闭钩子已装 | 全部先关闭/解除/释放捕获，再隐藏 |
| 抑制期间异步结果（复制完成、移动确认、图标就绪、截图完成）到达 | 结果照常消费、数据收敛；定时器/Toast/重绘/请求被 `IsSurfaceActive()` 拦截 |
| 偏好隐藏 / 显示切换 | 定义 `IslandMonitorNeeded() = preferences_.island_visible || (preferences_.dock_visible && appearance_ == ThemeKind::Adaptive)`，`SyncImmersiveGuardEnabled()` 仅在需要监测或待打开探测中请求启用 Guard。`SetIslandVisible(false)`：置偏好并保存、清待办、隐藏灵动岛；若 `IslandMonitorNeeded()`（Dock 可见且自适应）则保持 Guard 监测但不展示岛，否则 `SetEnabled(false)`：若 `CanResumeIslandProbe(snapshot.settled, snapshot.suppressed, snapshot.session_occluding)` 尚未成立则「待停用」保持监测与抑制态，直至确认快照才真正 `Disabled`，否则立即 `Disabled`；`SetIslandVisible(true)`：置偏好并保存，`SyncImmersiveGuardEnabled()`；若 Guard 原为 `Disabled` 则启用进入 `Pending`，待首帧 `Clear` 展示；若 Guard 已启用（含仅 Dock 自适应监测而处于 `Clear`/`Suppressed`/`Pending`）则 `SetEnabled(true)` 幂等保持当前可用态，当 `availability == Clear && !exiting_ && !DragOutActive()` 时直接 `ShowIsland()`（并 `media_.Refresh(true)`），`Suppressed`/`Pending` 保持隐藏等待对应转换 |
| 单实例唤起 / 托盘左键（Open 请求） | `startup_phase_ == true` 时一律只记 `pending_open_`（不改偏好、不展示、不展开），由 `PlayStartupEntrance` 启动收尾统一结算；非启动期按 `DecideIslandOpenRequest(avail, pref, exiting)`：`exiting` 或 `Suppressed` → `Ignore`（不改偏好、不展开）；`Clear` → `ShowAndExpand`（仅当偏好隐藏时 `persist_preference=true`，同步置可见保存）；`Pending` → `AwaitPending`（记 `pending_open_`，不改偏好）；`Disabled` → `BeginProbe`（记 `pending_open_` 并启用探测进入 `Pending`，**不提前写偏好**）。若 Guard 正处于待停用，产生 `AwaitPending`/`BeginProbe` 时同时调用 `CancelPendingDisable()` 取消待停用并保留待办；待办在 `Pending→Clear` 结算（按偏好决定持久化并显示展开）；任意到 `Suppressed` 的转换无条件清待办，若偏好隐藏且 `!IslandMonitorNeeded()` 再按上一条请求停用（占用/保持中则待停用），偏好不变 |
| 启动即全屏 / 启动编排 | 启动时若 `IslandMonitorNeeded()` 才启用 Guard（岛偏好可见或 Dock 自适应可见），否则 Guard 保持 `Disabled`；`startup_phase_=true` 期间回调只更新资源/日志/清理 Suppressed 待办，不展示；`PlayStartupEntrance` 在 `WaitForDesktopReady` 后仅当偏好显示灵动岛且 Guard 已启用仍 `Pending` 时最多追加 150ms 消息泵等待首帧；`startup_phase_=false` 后统一结算启动展示与 `pending_open_`：若 `Clear` 且（偏好可见或待办打开）则先 `ShowIsland()`（待办命中时置偏好可见保存并 `Expand()`、清单）；`Suppressed`、偏好隐藏（含仅 Dock 监测）或超时仍 `Pending` 则仅 Dock 立即入场不预留空档（首帧 settled 前 Dock 探针按门槛保持暂停）；灵动岛已展示且动画开启时 Dock 按原 90ms 错峰，否则 Dock 立即入场；超时晚到 `Clear` 由非启动回调按标准流程展示/结算待办 |
| 关机 / 退出（含取消） | `WM_CLOSE`、托盘退出、`PlayExitAndWait`、`WM_QUERYENDSESSION`、`WM_ENDSESSION(TRUE)` 均先 `BeginExit()`（置 `exiting_`、清 `pending_open_`、请求停用 Guard 并清待办）；`WM_QUERYENDSESSION` 在拖出模态中只置状态并返回 TRUE，不嵌套泵/不触碰窗口；普通情况播放正常退场；`WM_ENDSESSION(FALSE)`（关机取消）复位 `exiting_`/`system_shutdown_` 与退出动画状态；非模态时按偏好与当前可用态重新启用 Guard 并恢复灵动岛与 Dock，拖出模态中仅复位 `exiting_` 并登记 `restore_deferred_`（Dock 可即时恢复），由 `TryBeginDragOut` 收口后再展示/启帧；`WM_ENDSESSION(TRUE)` 若在拖出模态中只置退出标志与 `hide_deferred_hard=true` 待收口，否则调用 `IslandWindow::HardHide()`（同步置 `visible_=false` 并清理后直接隐藏） |
| 抑制期间主题/场景样本到达 | 只更新字段并标记延迟，不启过渡帧；进入抑制时已清空岛体旧场景；恢复展示时由 `ResetToCompact → ApplyRoleTokens(false)` 以保守样本应用，新样本到达后平滑更新 |
| 显示模式/分辨率变化 | 仅 `WM_DISPLAYCHANGE` 与 `WM_SETTINGCHANGE` 的 `WorkArea`/`Display` 区域经 100ms 节流合并调用 `NotifyDisplayConfigurationChanged()`：请求探测并调用 `RestartExitHold(now)` 重新起算退出保持；`area == nullptr` 或无关设置广播忽略 |
| `session_occluding` 变化（可用态不变） | 探针每次实时判定更新 `session_occluding`，Guard 无论在 `Pending/Clear/Suppressed` 均检测其变化并回调 `OnOcclusionChanged(bool)`；应用更新 `session_occluding_` 后立即 `SyncBackdropProbe()`：`session_occluding == true` 立即暂停并释放 DDA；为假时仅记录，只有最新快照满足 `CanResumeIslandProbe(snapshot.settled, snapshot.suppressed, snapshot.session_occluding)`（可用态已 `Clear` 确认）或已确认进入 `Disabled` 后才调用 `SetPaused(false)`/`UpdateProbeState`。此同步不依赖可用态边沿，也不改写抑制态或偏好 |
| 抑制期用户隐藏偏好（`Suppressed → Disabled/待停用`） | 清待办、记录抑制退出日志；若最新快照尚未满足 `CanResumeIslandProbe(snapshot.settled, snapshot.suppressed, snapshot.session_occluding)`（占用未解除或抑制保持期未结束）则进入待停用保持监测与抑制（保持探针暂停、岛隐藏），直至确认快照后进入 `Disabled`；否则立即 `Disabled`，`SyncBackdropProbe()` 恢复探针至 `UpdateProbeState` 管理 |
| 清除开机/退出残余 | `Shutdown` 先 `guard_.RequestStop()`/`DetachNotify()`，再共享预算内 `JoinFor`，依次 `guard_`、`dock_`、`island_`、其他窗口、host 销毁 |

### 5.6 可用态联动矩阵

应用定义 `IslandMonitorNeeded() = preferences_.island_visible || (preferences_.dock_visible && appearance_ == ThemeKind::Adaptive)`；`SyncImmersiveGuardEnabled()` 仅在 `IslandMonitorNeeded() || 存在待打开探测` 时请求启用 Guard，否则请求停用；Guard 启用仅因 Dock 自适应监测时，`Clear` 可用态下不展示灵动岛，仅维持监测与探针管理。Guard 仅在 UI 线程消费快照：`ResolveIslandAvailability(actual_enabled, snapshot.settled, snapshot.suppressed)` 推导新可用态；代际不匹配或 `Disabled` 时忽略消息。Guard 维护 `desired_enabled_` 与实际 `actual_enabled_`：当请求停用而 `CanResumeIslandProbe(snapshot.settled, snapshot.suppressed, snapshot.session_occluding)` 尚未成立（屏幕占用中或仍处于退出保持）时保持 `actual_enabled_=true` 待停用，直至出现满足该门槛的确认快照才真正停用；否则立即停用。状态/窗口/回调顺序：先更新 Guard 可用态与 `island_.SetImmersiveSuppressed(new == Pending || new == Suppressed)`，再无锁回调 `ApplyAvailability(from, to)`；`session_occluding` 变化另走 `OcclusionCallback(bool)`，可在可用态不变时触发。若回调内调用 `SetEnabled`，Guard 仅记录目标并在当前回调返回后应用，禁止嵌套回调。

| 转换 | 窗口与资源动作 |
| --- | --- |
| `Disabled → Pending` | Guard 置抑制标记 true；暂停灵动岛资源；不展示 |
| `Pending → Clear` | Guard 清抑制标记；恢复资源/探针；若 `startup_phase_` 仅记录；否则：`pending_open_` → 按 `DecideIslandOpenRequest(Clear, pref, exiting)` 持久化偏好（若需要）、`ShowIsland()+Expand()`、清待办；否则偏好可见且未退出且非拖出 → `ShowIsland()`；偏好隐藏但 `IslandMonitorNeeded()`（Dock 自适应）时保持监测不展示；若 `!IslandMonitorNeeded() && !pending_open_` 则经 `SyncImmersiveGuardEnabled()` 请求停用；随后 `media_.Refresh(true)` |
| `Pending → Suppressed` | 置抑制标记 true；暂停资源；记录进入日志；**无条件清 `pending_open_`**；若偏好隐藏则延后 `SetEnabled(false)`（占用中进入待停用） |
| `Pending → Disabled` | 清抑制标记 false；清待办；按 `UpdateProbeState` / `SyncBackdropProbe` 收尾探针 |
| `Clear → Suppressed` | `SetImmersiveSuppressed(true)` 触发隐藏与静默；清空岛体旧场景；暂停媒体/探针；按最新 `session_occluding` 由 `SyncBackdropProbe()` 暂停/保留探针；记录进入日志 |
| `Clear → Disabled` | 清抑制标记 false；清待办；`HideIsland`；`SetActive(false)` 已由 Guard 执行；`SyncBackdropProbe()` / `UpdateProbeState` 按 Dock 与 `session_occluding` 管理探针 |
| `Suppressed → Clear` | 清抑制标记 false；只有最新快照满足 `CanResumeIslandProbe(snapshot.settled, snapshot.suppressed, snapshot.session_occluding)` 才 `SetPaused(false)` 并重置采样冷却，随后 `UpdateProbeState`、`RequestSceneSample`；若 `exiting_ || DragOutActive` 仅更新状态不展示；否则偏好可见且允许展示 → `ShowIsland()`；偏好隐藏时若 `IslandMonitorNeeded()` 保持监测不展示，否则请求 `SetEnabled(false)`（满足门槛才进入 `Disabled`）；`media_.Refresh(true)`；记录退出日志与持续时长 |
| `Suppressed → Disabled` | 仅当最新确认快照满足 `CanResumeIslandProbe(snapshot.settled, snapshot.suppressed, snapshot.session_occluding)`（即快照已转为 `suppressed=false` 且无占用）时：清抑制标记；`SyncBackdropProbe()`（此时无抑制且无占用 → 解除暂停）并 `UpdateProbeState`；清待办；隐藏窗口（已隐藏则无操作）；记录退出日志 |
| `可用态不变，session_occluding 变化` | Guard 触发 `OcclusionCallback(bool)`；应用更新 `session_occluding_` 并 `SyncBackdropProbe()`：`session_occluding == true` 立即暂停并释放 DDA；只有当最新快照满足 `CanResumeIslandProbe(snapshot.settled, snapshot.suppressed, snapshot.session_occluding)`（可用态已 `Clear`）或进入 `Disabled` 确认无占用时才恢复采样/`UpdateProbeState`，退出保持期与单帧瞬时负向不恢复；不触发展示/隐藏，不改偏好；若处于待停用且新快照满足该门槛，Guard 随即转入 `Disabled` |
| `Disabled → Clear/Suppressed` | 不可达（启用必经 `Pending`） |

- `ApplyAvailability` 展示与展开统一经过 `IslandPresentationAllowed` 或 `pending_open_` 决定（校验 `!exiting_ && !DragOutActive`）；拖出模态期间仅更新资源/日志/待办状态，窗口最终状态由 `IslandWindow` 延迟收口统一结算。
- `session_occluding_` 在应用层独立保存，不因 `Disabled` 立即清零；仅在收到 `settled` 且 `session_occluding==false` 的新快照或应用重新启用后更新，确保全屏占用期间环境光探针不重启。
- 日志归属：Guard 在 `* → Suppressed` 记录进入时刻与快照字段（状态机 `reasons`、`quns_raw`、`foreground_fullscreen`）；`Suppressed → Clear/Disabled` 记录退出、原因与持续时长；保持期内原因位变化不重复记录；`session_occluding` 变化仅用于资源分流不写抑制日志。

---

## 6. 架构与模块设计

### 6.1 分层与依赖方向

```text
app/immersive_guard（协调：可用态状态机、探测启停、边沿回调与日志计时）
   ├─▶ platform/immersive/immersive_probe（工作线程：WinEvent 钩子、采样、快照）
   │        └─▶ platform/immersive/immersive_classifier（纯判定、类表、迟滞状态机，无 Win32 依赖）
   └─▶ ui/island/island_window（表现抑制与全链路静默，不知道系统探测细节）
ui/island/island_presentation.h（纯可用态推导、展示仲裁、打开请求决策，App/Guard/单测共用）
app/app（消息路由、偏好与退出仲裁、资源暂停/恢复与日志）
```

- 依赖单向：`app → ui/island`、`app → platform`；`ui/island` 不依赖平台探测模块；`classifier` 与 `island_presentation.h` 为叶子模块。
- 探测器不触碰窗口对象与偏好；窗口不调用系统探测 API。

### 6.2 新增模块契约

#### `src/platform/immersive/immersive_classifier.h/.cpp`（纯逻辑，无 `<windows.h>`）

```cpp
namespace gw {

struct ScreenRect { int32_t left{0}, top{0}, right{0}, bottom{0}; };

struct WindowSurfaceFacts {
    bool valid{false};
    bool shell_window{false};
    bool own_process{false};
    bool visible{false};
    bool minimized{false};
    bool cloaked{false};
    bool has_caption{false};
    bool resizable_frame{false};
    bool maximized{false};
    ScreenRect frame{};
};

struct ForegroundFacts {
    bool known{false};
    bool on_target_monitor{false};
    WindowSurfaceFacts primary{};
    std::array<WindowSurfaceFacts, 4> owners{};  // 根所有者链，最多 4 层
    int owner_count{0};
};

struct ImmersiveEvidence {
    uint64_t timestamp_ms{0};
    bool quns_query_ok{false};
    uint32_t notification_state{0};
    bool target_valid{false};
    ScreenRect target_monitor{};
    ForegroundFacts foreground{};
};

enum class ImmersiveReason : uint32_t {
    None = 0,
    D3dFullscreen = 1u << 0,
    PresentationMode = 1u << 1,
    GeometricFullscreen = 1u << 2,
};

struct ImmersiveVerdict {
    bool raw_suppressed{false};
    uint32_t reasons{0};
    bool foreground_fullscreen{false};  // 日志用：几何/前台是否构成主屏全屏
    bool session_unavailable{false};    // QUNS_NOT_PRESENT：不可判定，状态机保持原态
    bool session_occluding{false};      // 实时分流依据：几何或 D3D 实际占用主屏（不含演示模式）
};

// 专用外壳类匹配：字符串精确比较，可单测；不排除 CoreWindow/ApplicationFrameWindow。
bool IsImmersiveShellChromeClass(std::wstring_view class_name);

bool CoversAtLeast(const ScreenRect& frame, const ScreenRect& monitor, double fraction);
ImmersiveVerdict EvaluateImmersive(const ImmersiveEvidence& evidence);

// 迟滞状态机：立即进入、持续负向满 hold_ms 才退出；纯时间注入，可确定性单测。
// next_wake_ms 语义：0 表示无待唤醒；非 0 时为退出到期时刻，调用方到期后必须先重新采样再 Update。
class ImmersiveStateMachine {
public:
    bool Update(const ImmersiveVerdict& verdict, uint64_t now_ms, uint64_t exit_hold_ms,
                uint64_t* next_wake_ms);
    void RestartExitHold(uint64_t now_ms);
    bool suppressed() const;
    uint32_t reasons() const;
    void Reset();
private:
    ...
};

}
```

`ImmersiveProbe` 负责把 Win32 事实翻译为 `ImmersiveEvidence`（物理像素、专用外壳类表、所有者链、QUNS、前台显示器判定）；判定、类匹配、状态机保持纯逻辑并覆盖单测。

#### `src/platform/immersive/immersive_probe.h/.cpp`（工作线程与快照）

```cpp
struct ImmersiveSnapshot {
    bool settled{false};
    bool suppressed{false};
    uint32_t reasons{0};
    uint32_t quns_raw{0};
    bool foreground_fullscreen{false};
    bool session_occluding{false};  // 每次采样实时判定（几何或 D3D），不受原因位冻结与演示模式影响；NOT_PRESENT 沿用上次值
    uint64_t generation{0};
    uint64_t revision{0};
};

class ImmersiveProbe {
public:
    ImmersiveProbe(HWND notify, UINT changed_message);
    ~ImmersiveProbe();

    void Start();                        // 工作线程生命周期内仅启动一次
    void SetActive(bool active);         // 异步：锁内切 active/代际，立即返回；暂停由工作线程注销钩子并无限等待
    void Request();                      // 唤醒线程立即采样（合并）
    void RequestRestartHold();           // 显示配置变化：请求重置退出保持计时并采样
    ImmersiveSnapshot Current() const;
    void DetachNotify();                 // 同锁清空 HWND；返回后新投递不可能发生
    void RequestStop();
    bool JoinFor(unsigned timeout_ms);   // 有界等待；超时分离，线程经 shared_ptr<State> 自净
};
```

- **共享状态纪律**：线程入口捕获 `std::shared_ptr<State>`，绝不捕获 `this`；`State` 含互斥量、停止/唤醒事件、快照、active/generation、通知 HWND 与 alive。所有公共方法锁内操作。
- **代际与发布校验**：每次采样前记录 `generation` 与 `active`；采样完成准备发布时在**同一互斥区**校验 `alive && active && generation == state.generation`，通过后才写快照并调用 `PostMessageW`；`SetActive(false/true)` 在锁内切换 active 并递增 generation、复位快照 `settled=false`，在途旧样本因代际不符被丢弃；`DetachNotify` 在同一互斥区清空 HWND/alive，保证返回后无新的投递，UI 的 `OnProbeMessage` 还需校验活跃可用态与代际。
- **线程模型**：工作线程 `PeekMessage` 建立消息队列，`MsgWaitForMultipleObjects(2, {stop_event, wake_event}, FALSE, timeout, QS_ALLINPUT)` + `PeekMessage/DispatchMessage` 驱动；模式与 `PointerWatch::Run` 一致；`SetThreadDpiAwarenessContext(PER_MONITOR_AWARE_V2)`。
- **WinEvent 钩子**：仅 active 时由工作线程安装 `EVENT_SYSTEM_FOREGROUND`、`EVENT_OBJECT_LOCATIONCHANGE` 与前台候选链路的 `SHOW/HIDE/CLOAKED/UNCLOAKED`；回调只做 HWND/对象 ID 比较与置位；停用/停止时由工作线程自行注销；不触碰 UI 线程消息队列。
- **采样缓存**：每次采样后缓存前台候选链路 HWND 集合供回调过滤，回调内不调用任何窗口查询 API；`foreground_fullscreen`、状态机 `reasons` 与实时 `session_occluding` 随快照发布供日志与资源判定。
- **快照发布条件**：`settled`、`suppressed`、状态机 `reasons` 或实时 `session_occluding` 任一变化即递增 revision 投递；`session_unavailable` 时跳过状态机 Update 且保持上次 `session_occluding`。
- **等待与唤醒**：无任务且 active 时最多等到 1Hz 兜底；退出保持到期按 `next_wake_ms` 精确唤醒并**先重新采样再 Update**；`RequestRestartHold` 先调用 `state_machine.RestartExitHold(now)`（保持期内延长计时）再采样；非 active 时等待谓词仅含停止/激活事件，不轮询。
- **退出与异常**：线程异常退出前在锁内置 `failed=true` 并发布终态快照 `settled=true, suppressed=false, session_occluding=false` 后通知（避免可用态 `Clear` 而探针恢复门槛永假）；`failed` 后 `SetActive(true)` 保留终态快照且不重启线程，立即（或由 Guard 同步读取）使可用态收敛为 `Clear`，不会永久停在 `Pending`；`RequestStop` 唤醒等待（含被暂停/空闲阻塞）；`JoinFor` 超时后仅分离共享 `State`；`DetachNotify` 先于 join 调用。

#### `src/app/immersive_guard.h/.cpp`（应用协调）

```cpp
class IslandImmersiveGuard {
public:
    using ChangeCallback =
        std::function<void(IslandAvailability from, IslandAvailability to)>;
    using OcclusionCallback = std::function<void(bool session_occluding)>;

    IslandImmersiveGuard(IslandWindow& island, HWND host, UINT probe_message);
    ~IslandImmersiveGuard();

    void Start();
    void SetEnabled(bool enabled);
    void CancelPendingDisable();              // 取消待停用，保留当前监测与待打开请求
    void RequestProbe();
    void NotifyDisplayConfigurationChanged();  // RequestRestartHold + Request
    void OnProbeMessage();
    IslandAvailability availability() const;
    bool suppressed() const;
    bool clear() const;
    bool enabled() const;
    bool occlusion_drain_pending() const;  // 待停用期间保持探测直到 session_occluding 解除
    ImmersiveSnapshot snapshot() const;
    void SetChangeCallback(ChangeCallback callback);
    void SetOcclusionCallback(OcclusionCallback callback);
    void RequestStop();
    void DetachNotify();
    bool JoinFor(unsigned timeout_ms);
    bool change_pending_disable() const;  // 回调内请求禁用，回调返回后统一应用
private:
    ...
};
```

- `SetEnabled(true)` **幂等**：若 `desired_enabled_` 已为 true 且实际处于启用/待停用，仅取消待停用并保持当前可用态、代际与窗口抑制标记，不重启探测、不回到 `Pending`；仅当实际停用（`Disabled`）时才递增 Guard 代际、`probe.SetActive(true)`、进入 `Pending` 并同步 `island_.SetImmersiveSuppressed(true)`。若探针已进入 `failed` 终态，`probe.SetActive(true)` 保持终态快照，Guard 随后同步读取快照直接收敛为 `Clear`（不滞留在 `Pending`）。
- `SetEnabled(false)`：置 `desired_enabled_=false`；若 `CanResumeIslandProbe(snapshot.settled, snapshot.suppressed, snapshot.session_occluding)` 尚未成立（占用中或抑制退出保持中），保持实际启用进入「待停用」（探测继续监测并维持抑制），直到出现满足该门槛的确认快照才真正 `probe.SetActive(false)` 并转 `Disabled`；否则立即停用转 `Disabled` 并同步 `island_.SetImmersiveSuppressed(false)`（仅清标记，不展示）。
- `CancelPendingDisable()`：将 `desired_enabled_=true` 并取消待停用（用于待停用期间收到新的打开请求，保留当前 `Pending` 并继续等待首帧，避免请求被停用清待办丢弃）。
- `OnProbeMessage`：实际停用（`Disabled` 且无待停用）时忽略；读取 `snapshot()`（校验代际与活跃状态）→ `ResolveIslandAvailability(actual_enabled, settled, suppressed)`；可用态变化时先按 `new == Pending || new == Suppressed` 更新窗口抑制标记，再无锁调用 `ChangeCallback`；`session_occluding` 变化独立于可用态调用 `OcclusionCallback`；回调期间调用 `SetEnabled` 只记录目标，在当前回调返回后应用一次，不嵌套回调。
- 仅当从实际停用（`Disabled`）进入 `Pending` 时，才递增代际并强制 `Probe::SetActive(true)` 触发首帧采样；已启用/待停用时的 `SetEnabled(true)` 幂等，不重置探测、不回到 `Pending`；旧 queued 消息因代际/当前快照读取而被忽略或读取到新值。
- `NotifyDisplayConfigurationChanged()` 透传 `probe.RequestRestartHold()`。

#### `src/ui/island/island_presentation.h`（纯头文件）

- `IslandAvailability`、`ResolveIslandAvailability`、`IslandPresentationAllowed`、`IslandOpenAction`、`IslandOpenDecision`、`DecideIslandOpenRequest`（见 5.1），无任何依赖。

#### `src/ui/island/island_window_immersive.cpp`（表现抑制）

- `IslandWindow` 新增公开 `SetImmersiveSuppressed(bool)`、`ImmersiveSuppressed()`、`DragOutActive()`、`HardHide()`；私有 `IsSurfaceActive()`、`SuspendForImmersive()`、`ApplyDeferredPresentation()`、`resume_hover_guard_`、`immersion_deferred_`、`hide_deferred_*`（含硬隐藏）、`restore_deferred_`。
- `HideIsland`：`drag_out_active_` 时记录延迟隐藏参数（含硬隐藏标志）并返回；正常路径清理交互/菜单/钩子、补杀 `kFilePollTimer`、取消基类设备重试、按 `exit_shell_ms` 缩放时长反向退场或启动退场；`SlideOut` 使用退场时间线壳体剩余时长。
- `ShowIsland`：前置 `if (immersive_suppressed_ || drag_out_active_) return;`；窗口不可见时先 `entrance_.Stop()` 再标准入场；可见退场被重唤才反向；完成后按 5.4 设置恢复悬停守卫；`ResetToCompact` 不覆盖独立 `resume_hover_guard_`。
- `HardHide`：同步置 `visible_=false` 并清交互、菜单、空白关闭钩子、悬停巡检、全部 7 枚定时器、基类设备重试，再基类 `Hide()`；用于 `WM_ENDSESSION(TRUE)` 与关机兜底；拖出模态期间不直接调用，由收口结算。

### 6.3 修改点清单

| 文件 | 改动 |
| --- | --- |
| `src/platform/immersive/immersive_classifier.h/.cpp` | 新增纯判定、类匹配、几何/所有权组合、迟滞状态机与 `RestartExitHold` |
| `src/platform/immersive/immersive_probe.h/.cpp` | 新增工作线程、WinEvent 钩子（含前台事件）、代际发布、采样缓存、共享状态生命周期 |
| `src/app/immersive_guard.h/.cpp` | 新增应用协调、可用态状态机、日志计时、延后禁用结算 |
| `src/ui/island/island_presentation.h` | 新增纯可用态推导/展示仲裁/打开请求决策 |
| `src/ui/island/island_window_immersive.cpp` | 新增抑制进入/恢复、拖出延迟收口、恢复悬停守卫、`HardHide` |
| `src/ui/island/island_window.h` | 声明公开抑制接口、`DragOutActive`、`HardHide`、私有状态与守卫方法 |
| `src/ui/island/island_window.cpp` | `ShowIsland` / `Expand` 抑制守卫与残余退场复位；`OnFrame` 退场分支逐帧 `Refresh` 并返回忙碌态；`HideIsland` 补杀定时器/取消设备重试/拖出延迟，`SlideOut` 时长取退场时间线壳体剩余时长；`ShowToast` 活跃守卫；`IslandEntranceSpec` 增加 `exit_shell_ms=320`；`OnDpiChanged` / `OnDisplayChange` / `OnSettingChange` 在非活跃表面仅 `environment_.Invalidate()`，不调用 `ApplyGeometry` / `RequestFileIcons` / `Render` |
| `src/ui/island/island_window_data.cpp` | 全部数据回调按 `IsSurfaceActive()` 门控定时器、帧、重绘、缩略图/图标请求；令牌/样本延迟门控只判 `immersive_suppressed_ || drag_out_active_` |
| `src/ui/island/island_window_actions.cpp` | `OnCopyCompleted`、复制/移除反馈路径的 `ArmFeedbackTimer` / `Refresh` 门控 |
| `src/ui/island/island_window_drop.cpp` | 抑制守卫拒绝拖入；DropTarget 四回调抑制期返回 `DROPEFFECT_NONE` 并清空缓存；拖入页签恢复无副作用版本 |
| `src/ui/island/island_window_drag_out.cpp` | 模态收尾统一结算延迟展示/主题/帧/指针/悬停/Toast；`finalize_move` 始终提交 |
| `src/ui/island/island_window_input.cpp` | 输入入口与 `OnTimer` 抑制守卫；`UpdateCursorHover` 活跃守卫 |
| `src/ui/core/window/composited_window.h/.cpp`、`composited_window_device.cpp` | `Render()` 不可见且非 `Appearing` 早退并清 `render_pending_`；新增 `CancelDeviceRetry()` 清除 `kDeviceRetryTimerId`；`ScheduleDeviceRetry` / 设备恢复广播跳过不可见或抑制窗口，避免隐藏后重装重试定时器 |
| `src/ui/core/motion/entrance_timeline.h/.cpp` | `EntranceSpec` 增加 `exit_shell_ms`（默认回退 `shell_ms`）；保留既有 `shell_ms`、`content_ms`、`content_exit_ms`、`shell_delay_ms`、`content_delay_ms` 字段；`Start(Exit)` 含 `shell_delay_ms × time_scale`，`Start(Exit)` 与 `Reverse(→Exit)` 壳体与内容基时长（`exit_shell_ms` / `content_exit_ms`）均乘剩余行程与 `time_scale`，`Reverse(→Enter)` 用 `shell_ms` / `content_ms`；`Reverse` 增加 `time_scale` 参数（默认 1.0） |
| `src/platform/backdrop/backdrop_probe.h/.cpp` | 新增 `SetPaused(bool)`：锁内更新 `paused_` 并 `notify_all` 唤醒工作线程，非阻塞返回；暂停时在同一锁内清空 `pending_` 与 `results_`（均为有界小容器，快速完成），不触碰 DDA/设备与工作线程独占字段；`ResetDuplication()`、`last_sample_ms_`/`retry_after_ms_` 重置、实际采样全部由工作线程独占执行（DDA/设备释放仅在暂停分支；恢复后由工作线程重置采样间隔与失败冷却）；暂停置位后在途采样返回时锁内检查 `paused_`/防重入，丢弃结果、不写 `results_`、不投递，待工作线程进入暂停分支再 `ResetDuplication`；等待谓词含 `!running_`、`!paused_`、待处理请求；`Request` 在暂停时锁内忽略；`Stop` 置 `running_=false` 并唤醒；空闲等待取消 200ms 轮询唤醒 |
| `src/app/app.h/.cpp` | 新增 `exiting_`、`startup_phase_`、`pending_open_`、`session_occluding_`、`backdrop_paused_`、`QueryEndSession`/取消恢复、`BeginExit()`、`IslandMonitorNeeded()`、`SyncImmersiveGuardEnabled()`（偏好/主题/Dock 变化联动；仅 Dock 自适应监测时 Clear 不展示岛）、Guard 成员与 `ChangeCallback`/`OcclusionCallback`、可用态矩阵、`SyncBackdropProbe()`（暂停按实时 `session_occluding` 立即执行；恢复须满足 `CanResumeIslandProbe` 或 `Disabled` 无占用）、`OnOcclusionChanged`、抑制进入清零自身 `island_scene_` 并下发无效样本、非 `Clear` 时 `ApplyAppearance`/`ApplySceneSamples` 对岛体使用无效样本/丢弃结果、启动结束统一结算待打开请求、面板/轮询/探针/样本/主题联动；`UpdateProbeState` 尊重 `session_occluding`/`backdrop_paused_` 不启动新探针；`WM_ENDSESSION(0)` 非模态/模态恢复；`ShowIsland`/偏好入口受 `exiting_` 守卫；`SetAppearance`/`SetDockVisible` 后调用 `SyncImmersiveGuardEnabled()` 与 `SyncBackdropProbe()` |
| `src/base/messages.h` | 新增 `kImmersiveChanged` |
| `CMakeLists.txt` | 主程序加入新源文件；测试目标加入 `immersive_classifier.cpp` 与 `immersive_tests.cpp` |
| `src/tests/immersive_tests.cpp` | 新增独立测试文件与 `RunImmersiveTests()`；主 `tests.cpp` 仅追加一行调用 |

### 6.4 线程与生命周期

- 探测线程随 `App::Run` 在 `CreateUi` 后创建并 `Start()`，`App::Shutdown` 停止。
- 停止顺序：`Shutdown` 将 `guard_.RequestStop()` / `DetachNotify()` 与剪贴板/截图/目录/媒体/任务队列并列；统一 `RemainingMs(deadline)` 有界等待；随后 `guard_.reset()` → `dock_.reset()` → `island_.reset()` → 其他窗口 → 销毁 `host_`。
- 工作线程严禁触碰 `App`、`IslandWindow` 成员；界面线程零 QUNS/窗口属性/DWM 查询；UI 消息处理只读快照。

---

## 7. 时序与动效规格

### 7.1 进入抑制

| 项 | 数值/行为 |
| --- | --- |
| 前台切换 | 现有前台事件 → `RequestProbe`（冗余）+ 工作线程前台钩子；立即采样；预算 ≤100ms 得到快照 |
| 几何切换（F11 / Alt+Enter / 无前台切换） | 工作线程事件即时采样 + 连续事件 100ms 节流（峰值 ≤10Hz）+ 末次事件后 100ms 复核；稳定后 ≤250ms 得到最终快照 |
| 命中失效 | 快照应用同一 UI 消息回合内 `visible_=false` 且退场期 `HTTRANSPARENT` |
| 视觉收回（普通退场） | `HideIsland(0.45)`：内容 72ms 淡出；退场壳体延迟 24.75ms + 壳体 144ms ≈ 169ms；`SlideOut(0.144s)`（`0.32s × 0.45`）同步在 169ms 隐藏窗口；退场期间逐帧 `Refresh` |
| 视觉收回（入场中断反向） | `Reverse(now, 0, 0.45)`：无壳体延迟，壳体以 `exit_shell_ms(320) × 剩余行程 × 0.45`、内容以 `content_exit_ms(160) × 剩余行程 × 0.45` 计算（最长 144ms，内容 ≤72ms）；`SlideOut` 采用同一剩余壳体时长并与窗口隐藏终点对齐 |
| 全链路静默 | 隐藏后下一帧时钟（≤16ms）由基类不可见守卫停帧；7 枚定时器 + 设备重试定时器 + 钩子 + 探针/轮询在同一状态消息内停止 |
| 禁用动画 | 直接 `Hide()`，命中与视觉同时消失 |

### 7.2 退出抑制恢复

| 项 | 数值/行为 |
| --- | --- |
| 负向证据 | 事件路径：前台回到非全屏/几何恢复后立即采样为负 → 保持 600ms → 到期先重新采样确认 → 退出；总等待约 600ms + 采样耗时 |
| 兜底路径 | 事件丢失时 1Hz 首次采到负向 ≤1s，到期复核再加 600ms，最坏 ≤1.6s 进入恢复 |
| 恢复入场 | 可用态 `Clear` 且偏好可见未退出：`ShowIsland()` 若窗口已隐藏先停残余时间线，再标准 450ms 顶部入场，紧凑态起步 |
| 悬停守卫 | 光标若已停在岛体最终矩形内，`resume_hover_guard_` 生效，先离开再进入才能速览 |
| 资源恢复 | 进入抑制时 App 与窗口均清空岛体旧场景样本；`SyncBackdropProbe()` 仅在最新快照满足 `CanResumeIslandProbe(snapshot.settled, snapshot.suppressed, snapshot.session_occluding)`（可用态 `Clear` 确认）时 `SetPaused(false)` 并重置采样冷却，随后 `UpdateProbeState`、`RequestSceneSample`、`media_.Refresh(true)`；新样本到达前使用保守令牌，不使用过期场景 |

---

## 8. 异常、降级与日志

| 场景 | 行为 |
| --- | --- |
| `SHQueryUserNotificationState` 失败/未知值 | 仅几何判定有效，仍发布 `settled=true`；保持探测；限频 30s 告警 |
| DWM 扩展外框失败 | 回退 `GetWindowRect` |
| WinEvent 钩子安装失败 | 记录告警，退化为 App 前台事件/目录生命周期 + 1Hz 兜底，仍可收敛 |
| 探测线程异常退出 | 退出前置 `failed=true` 并发布 `settled=true, suppressed=false, session_occluding=false` 终态并通知；后续 `SetActive(true)` 保持终态不重启线程，Guard 收敛 `Clear` 不滞留 `Pending`；日志限频告警，避免永久抑制或探针门槛永假；退出流程有界等待不阻塞 |
| 探测线程停止超时 | `JoinFor` 超时分离，线程仅访问共享状态且 `DetachNotify` 已在锁内清空 HWND；代际校验丢弃在途结果 |
| 系统禁用动画 | 进入抑制直接隐藏；恢复沿用现有禁用动画直显路径 |
| 日志 | 进入/退出抑制边沿记录：方向、`reasons` 位掩码、`quns_raw`、`foreground_fullscreen`、抑制持续时间（退出时）；保持期内原因变化不重复记录。禁止记录窗口标题、路径、类名、HWND、PID；查询失败告警 30s 限频同一出口 |

---

## 9. 性能预算

| 项 | 预算 | 保证 |
| --- | --- | --- |
| 界面线程新增阻塞调用 | 0 | 系统查询与 WinEvent 回调全部在工作线程；`SetActive`/`Request` 非阻塞 |
| UI 线程全局位置钩子 | 0 | 事件钩子由工作线程安装、过滤与注销 |
| 探测采样频率 | 事件驱动（连续事件峰值 ≤10Hz）+ 1Hz 兜底 | 回调仅比较缓存 HWND 集合并置位；单次采样 O(1) 查询；退出保持按截止时刻精确重采样 |
| `Disabled` 时探测开销 | 0 次采样、无轮询 | `IslandMonitorNeeded()` 为假且无待打开探测时停用；工作线程等待仅含停止/激活事件；钩子已注销 |
| 隐藏灵动岛但 Dock 自适应可见 | 监测持续、全屏占用时 0 采集 | `IslandMonitorNeeded()` 包含 `dock_visible && Adaptive`；Guard 保持监测使全屏占用可被发现并暂停探针，不展示灵动岛 |
| 抑制期间灵动岛帧绘制 | 0 | 基类 `Render` 隐藏早退清脏标记 + 退场后停帧 + 数据入口门控 |
| 抑制期间灵动岛定时器/钩子 | 0 | 7 枚岛定时器 + 设备重试定时器全部停下；`ScheduleDeviceRetry` 跳过隐藏/抑制窗口；`DisarmClickAway`；`OnTimer` 早退 |
| 抑制期间环境光探针 | `session_occluding=true` 时 0 采集、DDA/设备释放；演示模式仅停岛体请求 | `SyncBackdropProbe()` 按实时 `session_occluding` 调用 `SetPaused(true)`（独立于原因位冻结与可用态），释放会话、无 200ms 空闲唤醒；`session_occluding` 变化即同步；Dock 在演示模式继续采样；占用未解除前不重启探针（待停用保持监测） |
| 状态机计算 | O(1) 纯算术 | 无锁、无分配 |
| 启动阶段 | 现有 `WaitForDesktopReady` 之后若仍 `Pending` 最多追加 150ms 消息泵等待首帧 | 通常首帧在就绪泵内已完成，不产生额外延迟；超时仅 Dock 入场，晚到 `Clear` 由回调恢复岛入场 |

> 说明：进入 `Suppressed` 后探测仍以事件驱动 + 1Hz 工作线程采样确认退出；该采样为退出所必需，不触碰 UI、不绘制、不启帧。

---

## 10. 测试计划

### 10.1 单元测试（`src/tests/immersive_tests.cpp`，随编码交付）

1. **QUNS 映射**：`RUNNING_D3D_FULL_SCREEN` + 主屏合格非装饰窗口且覆盖 ≥90% 正向；`PRESENTATION_MODE` 正向（无几何也正向）；`BUSY` 仅几何满足时正向；`ACCEPTS_NOTIFICATIONS` / `QUIET_TIME` / `APP` / 未知值 / 查询失败均不单独正向；`APP` + 几何全屏正向；`NOT_PRESENT` 输出 `session_unavailable=true`、`raw_suppressed=false`、原因位为 0、纯函数 `session_occluding=false`（探针层沿用上次实时遮挡值，列入 10.2 走查）；`NOT_PRESENT` 在未抑制时不进入状态机、在已抑制时不退出且不推进保持计时。
2. **副屏与 D3D**：副屏全屏、`BUSY` + 副屏全屏、`D3D` + 主屏已最大化装饰窗（`eligible=false`）、`D3D` + 主屏非最大化带标题栏可调整窗覆盖 95%（`standard_decorated` 拒绝）、`D3D` + 主屏无边框小窗（覆盖 <90%）、`D3D` + 主屏 Progman/本进程/cloaked 窗口均不抑制；`D3D` + 主屏合格无边框窗口覆盖 95% → 抑制；`D3D` 覆盖 90% 精确边界通过、89.9% 拒绝；跨屏覆盖主屏 → 抑制；`D3D` + `on_target_monitor=false` → 不抑制。
3. **几何判定**：无边框全屏覆盖目标逐边 ±2px 通过、±3px 或单边超出拒绝；负坐标显示器、空/零尺寸目标矩形、空窗口矩形安全拒绝；不可见/最小化/cloaked/shell/本进程不抑制；`IsZoomed + WS_THICKFRAME` 无标题栏（自定义标题栏最大化）与有标题栏均排除；仅 `IsZoomed` 无 `WS_THICKFRAME` 或仅带边框未最大化仍判定全屏；`covers_at_least` 90% 边界（89.9% 拒绝、90% 通过）。
4. **外壳类匹配**：`IsImmersiveShellChromeClass` 对 `Progman`/`WorkerW`/`Shell_TrayWnd`/`TaskListOverlayWnd` 等返回 true；`Windows.UI.Core.CoreWindow` 与 `ApplicationFrameWindow` 返回 false。
5. **所有者链**：前台小型 owned 对话框且第 2/4 层 owner 全屏覆盖目标 → 抑制；超过 4 层的 owner 不参与；无可覆盖 owner → 负向；owner 不可见/cloak/shell 被跳过。
6. **原因位与遮挡分流**：无短路全量求值；多原因位叠加稳定、幂等；`QUNS_BUSY` 不产生独立位；未知 QUNS 不产生位；查询失败仍可产出 `GeometricFullscreen`；`foreground_fullscreen` 标志与几何一致；`session_occluding` 在纯 `PRESENTATION_MODE` 为 false、在几何/D3D 命中为 true；与状态机原因位冻结解耦（保持期实时值可变化）。
7. **迟滞状态机**：首帧正向立即进入；单次负向未满 600ms 保持；`now - exit_since == hold_ms` 到期退出；`hold_ms=0` 立即退出；保持期正向取消退出；`next_wake_ms` 精确等于截止时刻且无待唤醒为 0；时间倒退（`now < exit_since`）无下溢并重计时；同一时刻重复调用幂等；`RestartExitHold(now)` 在保持期将 `exit_since_ms` 重置为 `now`，断言 `next_wake_ms == now + hold_ms`，正向时无操作且不改变原因位；`session_unavailable` 保持原抑制态与原因位且清除退出计时；`Reset` 清空状态与原因；保持期原因位保留。
8. **展示仲裁、可用态、探针门槛与打开请求**：`ResolveIslandAvailability`（enabled/settled/suppressed 全组合）；`IslandPresentationAllowed`（偏好/退出/拖出/四可用态全组合）；`CanResumeIslandProbe(snapshot_settled, snapshot_suppressed, snapshot_session_occluding)` 全组合仅 `settled && !suppressed && !occluding` 返回 true（用于探针恢复与 Guard 待停用完成）；`IslandOpenDecision DecideIslandOpenRequest` 全矩阵逐项断言：`exiting_=true` → Ignore、`persist_preference=false`；`Suppressed` → Ignore、`persist_preference=false`；`Pending` → `AwaitPending`、`persist_preference=false`；`Disabled` → `BeginProbe`、`persist_preference=false`；`Clear + 偏好可见` → `ShowAndExpand`、`persist_preference=false`；`Clear + 偏好隐藏` → `ShowAndExpand`、`persist_preference=true`。
9. **回归与时序**：既有全部单测不减少、不改弱断言并通过；`EntranceTimeline::Reverse` 默认行为不变；新增 `time_scale` 与 `exit_shell_ms` 用例：`Start(Exit)` 含壳体延迟 `shell_delay_ms × scale`（岛体配置 24.75ms + 144ms ≈ 169ms）；`Reverse(→Exit)` 无延迟，壳体取 `exit_shell_ms × 剩余行程 × time_scale`、内容取 `content_exit_ms × 剩余行程 × time_scale`（岛体配置壳体 ≤144ms、内容 ≤72ms）；`Reverse(→Enter)` 取 `shell_ms/content_ms × 剩余 × time_scale`；`TestEntranceTimeline` 原断言全部通过。

### 10.2 自动门禁与代码走查（编码阶段执行）

- `scripts/build-installer.ps1`（Release 增量）零警告零错误；`ctest --test-dir build -C Release --output-on-failure` 全量通过。
- 按项目约束不启动应用、不做实机交互与截图；以下路径采用强制代码走查清单逐项核对：`OnFrame` 退场重绘与返回忙碌态、拖出模态延迟收口（含硬隐藏与关机取消 `restore_deferred_`）、全部数据回调静默、关机取消/退出路径、`BackdropProbe` `SetPaused` 仅锁内标志 + `notify_all`、清队列/结果与 `ResetDuplication`/恢复重置全部在工作线程完成、暂停后在途采样丢弃不投递、`CompositedWindow::Render` 隐藏早退与设备重试清理（含 `ScheduleDeviceRetry` 跳过隐藏）、`ApplyRoleTokens` 门控、`ShowIsland` 残余退场复位、`session_occluding` 实时分流与演示模式仅过滤岛体请求/丢弃岛体结果、`NOT_PRESENT` 沿用上次遮挡值、`IslandMonitorNeeded()` 仅 Dock 自适应监测与 `SyncImmersiveGuardEnabled()`、启动结束待打开请求统一结算、待停用需 `CanResumeIslandProbe` 确认与 `CancelPendingDisable()`、App 侧 `island_scene_` 清零与非 `Clear` 时岛体无效样本/丢弃结果、`OnDpiChanged`/`OnDisplayChange`/`OnSettingChange` 非活跃守卫、`WM_SETTINGCHANGE` 区域过滤与 100ms 合并、`HideIsland` 反向传 `time_scale` 与 `SlideOut` 剩余时长对齐、回调内 `SetEnabled` 延后结算、日志字段白名单。

### 10.3 用户实机验收项（编码后由用户执行）

| 场景 | 观察点 |
| --- | --- |
| 独占全屏游戏 / 无边框全屏游戏 | 切入后灵动岛收回，顶部点击与滚轮交给游戏，无残留边缘条 |
| F11 浏览器 / 全屏视频 / 幻灯片放映 | 进入全屏收回；退出后约 600ms 起恢复紧凑态 |
| Alt+Tab 全屏应用互切 | 不闪回、不重新入场 |
| 游戏退出 / 分辨率切换 | 恢复后无悬停误展开；光标停在岛体时需先离开再进入才速览；数据最新 |
| 副屏全屏播放 | 主屏灵动岛保持显示 |
| 普通最大化 + 任务栏自动隐藏 | 普通窗口与 VS Code/Electron 自定义标题栏最大化不误隐藏灵动岛 |
| 演示模式（`PRESENTATION_MODE`） | 灵动岛抑制；Dock 自适应环境光持续正常采样 |
| 启动即全屏 | 启动不闪现灵动岛；仅 Dock 按原有节奏入场 |
| 托盘隐藏偏好 + 游戏启动 / 退出 | 始终不展示；偏好不被改写 |
| 抑制期单实例唤起 / 托盘左键 | 不改写偏好、不展开；退出全屏回到桌面后可正常唤起并展开 |
| 隐藏灵动岛 + Dock 自适应 + 全屏游戏 | 灵动岛不显示；全屏占用期间 Dock 环境光不采集；退出全屏后 Dock 采样恢复 |
| 无关系统设置广播（颜色/辅助功能等） | 不触发探测、不重置退出保持计时 |
| 关机取消 | 取消关机后灵动岛与 Dock 恢复，后续交互与偏好正常 |
| 待机 / 锁屏 | `NOT_PRESENT` 不进入也不退出抑制；锁屏后回全屏游戏不闪现、不误恢复；回桌面状态正常 |
| 系统禁用动画 | 进入全屏立即隐藏；退出全屏直接展示紧凑态，无中间态 |
| 抑制前处于展开/速览/主题过渡/自动隐藏 | 进入全屏统一收回且无残留；恢复后为紧凑态，不重播被放弃的展开与过渡 |
| 应用退出 / 关机 | 流程无卡顿、无残留进程 |

> 观测判据说明：编码阶段仅以构建、单测与代码走查验证；上表时延与「零开销」由常量/状态机推导与走查保证，实机由用户观察「无可见残留、无输入抢占、无闪现、数据最新」作为验收结果，不引入调试面板或遥测。

---

## 11. 风险清单

| 风险 | 影响 | 对策与残余边界 |
| --- | --- | --- |
| 特殊游戏全屏变体（保留可调整边框且非最大化、非独占 D3D，或 D3D 覆盖 <90%） | 可能漏判 | 规则采用 QUNS + 几何 + 所有者链；残余边界写入实机验收样本，如发现典型变体再修订判定，不以不可靠白名单兜底 |
| 任务栏自动隐藏时自定义标题栏最大化窗口铺满整屏 | 误隐藏 | 排除条件为 `IsZoomed && WS_THICKFRAME`（不要求标题栏）；UWP/F11/无边框全屏无此组合仍判定 |
| 多显示器混合 DPI / 跨屏窗口 | 坐标错位或误判 | 探测线程显式 PMV2、物理像素、逐边容差；跨屏覆盖主屏即抑制，副屏全屏不抑制；D3D 分支要求主屏合格且覆盖 ≥90% |
| 全屏过程中前台窗口短暂切换为 owned 弹窗 | 瞬时负向 | 所有者链参与几何判定 + 600ms 迟滞 + 到期复核 |
| 启动即全屏 | 入场闪现 | `Pending` 状态禁止展示，`startup_phase_` 期间不展示；首个 settled 为 `Suppressed` 直接跳过灵动岛入场 |
| OLE 拖出模态循环重入（含关机消息） | 状态错乱或崩溃 | 所有边沿与退出请求延迟到模态收尾结算；`finalize_move` 始终提交；关机消息不嵌套泵/不触碰窗口 |
| 偏好隐藏/单实例/关机取消/退出交叉 | 偏好被改写、窗口复活或永久失效 | 可用态枚举、`exiting_` 复位、待打开请求待首帧确认、Guard 延后禁用结算 |
| 隐藏窗口仍绘制 / 退场主题过渡 / 隐藏后定时器复活 | 违反零后台开销 | `Render` 隐藏早退、全部数据入口门控、定时器与设备重试清理、令牌延迟条件不含 `!visible_` |
| `BackdropProbe` 在独占全屏下持有 DDA 或与暂停/停止互锁 | GPU 开销、Dock 冻结或退出卡顿 | 仅屏幕实际占用时暂停；工作线程释放会话；`Stop` 唤醒暂停等待；恢复重置冷却；演示模式保持 Dock 采样 |
| 探测线程异常或退出超时 | 永久抑制或悬空回调 | 异常发布未抑制终态；共享状态 + 代际发布校验 + 有界 join + 锁内 `DetachNotify` |

---

## 12. 结构预算与目录治理

| 项 | 实测/方案 |
| --- | --- |
| `src/platform` | 已平铺 60+ 个文件、跨多领域；**不在平铺层继续新增文件**，新探测与判定模块放入新建领域子目录 `src/platform/immersive/` |
| `src/app/app.cpp` | 已超 1200 行超载；本次仅保留消息路由、条件守卫与成员（最小增量），新增协调职责全部下沉至 `src/app/immersive_guard.h/.cpp` |
| `src/tests/tests.cpp` | 已超 1200 行超载；新增单测放独立 `src/tests/immersive_tests.cpp`，主文件仅追加一行调用 |
| `src/ui/island/island_window.cpp` | 已进入 >800 行预警区；本次新增抑制实现放同域 `island_window_immersive.cpp`，原文件只加守卫与退场修正 |
| `src/ui/island/island_window_input.cpp` | 已进入 >800 行预警区；本次仅加抑制守卫，不新增职责；后续如再扩展需先拆分 |
| `src/ui/island` | 现有 17 个文件，新增 `island_window_immersive.cpp` 与 `island_presentation.h` 后共 19 个，未达 20 文件门禁 |
| 新文件规模 | 每个新文件单一职责、无形式拆分；`classifier` 与 `island_presentation.h` 无 Win32 依赖 |

---

## 13. 实施分期与门禁

| 阶段 | 内容 | 门禁 |
| --- | --- | --- |
| P1 | `immersive_classifier` + `island_presentation.h` + 新测试文件 | 单测全绿，构建零警告 |
| P2 | `immersive_probe` 工作线程 + WinEvent 过滤 + 代际发布 + 共享状态生命周期 | 构建通过，线程/退出纪律代码走查通过 |
| P3 | `IslandImmersiveGuard` + App 可用态/偏好/退出/关机取消/待打开/资源暂停联动 | 可用态与退出交叉矩阵走查通过，既有行为不回退 |
| P4 | `IslandWindow` 抑制守卫、退场/静默、拖入拖出边界、`CompositedWindow` 隐藏早退与设备重试清理、`EntranceTimeline` 退出时长对齐与缩放反向、`BackdropProbe` 暂停 | 代码走查覆盖 5.2/5.3/5.4/5.5/5.6 全部条目 |
| P5 | 全量回归审查与收尾 | 无阻断/高优先级遗留，全部自动门禁通过 |

---

## 14. 专家评审团记录

### 14.1 第一轮评审（初稿 → 问题已全部修订）

| 专家 | 第一轮结论 | 核心意见 |
| --- | --- | --- |
| Windows 平台与系统集成 | 不通过 | 时延判据自相矛盾；UWP/CoreWindow 与 owned 对话框漏判；QUNS_NOT_PRESENT 越界；钩子/唤醒设计不成立 |
| 交互架构与体验 | 不通过 | `OnFrame` 短路会吞掉退场；恢复悬停守卫顺序错误；偏好隐藏复位导致全屏闪现；退场形变重启钩子；拖入/反馈路径静默不全 |
| 可靠性与并发/生命周期 | 不通过 | 探测线程析构/通知悬空；OLE 模态边沿与隐藏重入；Guard 启停与偏好不同源；退出/关机门禁与数据回调清单不全；采样清理副作用 |
| 性能与资源治理 | 附条件通过 | 隐藏窗口仍整面绘制；数据回调重启定时器/帧；BackdropProbe/DDA 在抑制期保留；全局 LOCATIONCHANGE 频率风险；退场主题过渡启帧 |
| 测试与质量体系 | 附条件通过 | 自动门禁与实机验收混淆；偏好隐藏↔显示与抑制复位矛盾；D3D 多屏误判；状态机契约/纯逻辑抽离/生命周期竞态；结构数字与引用失准 |

### 14.2 第二轮评审（v2 → 问题已全部修订）

| 专家 | 第二轮结论 | 未闭合问题 | v3 修订落点 |
| --- | --- | --- | --- |
| Windows 平台与系统集成 | 附条件通过 | D3D 绕过 eligible 与定义不一致；位置过滤谓词需查询；自定义标题栏最大化误判；`SetActive` 同步阻塞；缺 `RestartExitHold`；退场残余相位；`WM_CLOSE`/托盘退出未置 `exiting_`；前台钩子失败兜底 | 4.2/4.4 统一 `eligible` 与 `maximized && resizable_frame`；4.6 缓存 HWND 集合、工作线程自装前台/位置/显隐钩子；6.2 `SetActive` 异步代际；状态机 `RestartExitHold`；6.2 `exit_shell_ms` 对齐与 `ShowIsland` 残余复位；5.5/6.3 `BeginExit` 覆盖全部退出入口 |
| 交互架构与体验 | 附条件通过 | 关机取消后 `exiting_` 永久锁死；`ApplyAvailability` 矩阵缺 Suppressed→Clear/Disabled；主题令牌门控含 `!visible_` 导致无法应用；启动编排与 Dock 错峰矛盾；缺保持重启契约；退场 `Refresh` 与返回忙碌态含糊；定时器口径；占位与重复类名 | 5.5/5.6 关机取消恢复与完整矩阵；`ApplyRoleTokens` 门控仅抑制/拖出；5.5/6.3/9 统一启动等待 150ms 与错峰规则；4.7/6.2 `RestartExitHold`；5.2 `OnFrame` 退场逐帧 Refresh + 返回忙碌；1.2/5.2 明确 7 枚岛定时器 + 设备重试清零；清理占位与重复项 |
| 可靠性与并发/生命周期 | 不通过 | `OnFrame` 退场重绘被短路；关机/拖出模态重入与取消；拖出结算主题/帧顺序；待打开 Pending→Suppressed 重入与来源；探测代际发布与在途采样；`DetachNotify` 投递竞态；`BackdropProbe` 暂停/Stop/恢复契约；启动等待与回调抢先展示 | 5.2 `OnFrame` 退场分支逐帧 `Refresh` 返回忙碌；5.5/5.6 关机取消、模态延迟与退出日志；拖出收尾主题不启帧且 `finalize_move` 解耦；5.6 Guard 延后禁用 + 完整矩阵；6.2 代际锁内校验发布/锁内 `DetachNotify`；`BackdropProbe` 暂停释放/Stop 唤醒/恢复重置；`startup_phase_` 回调只记录不展示 |
| 性能与资源治理 | 附条件通过 | 令牌门控冲突；BackdropProbe 暂停与 Stop/Start 互锁、`UpdateProbeState` 未受约束；演示模式全局暂停冻结 Dock；`OnFrame` 返回忙碌态；采样峰值预算缺失；启动 500ms 与 Dock 矛盾；恢复采样冷却；设备重试定时器口径 | 5.2/6.3 门控与 force 复位；`BackdropProbe` 工作线程释放 DDA、Stop 唤醒、恢复重置冷却、UpdateProbeState 受 `screen_occluded` 约束；5.2 按 `session_occluding` 分流演示模式；5.2/7.1 `OnFrame` 逐帧 Refresh + 返回忙碌；4.6/9 补 ≤10Hz 与 O(1) 采样预算；5.5/9 启动等待收敛 150ms；5.2 取消设备重试定时器 |
| 测试与质量体系 | 附条件通过 | D3D 测试与 4.4 矛盾；外壳类/所有者链不可测；日志字段与恢复边沿缺失；Dock 探针与演示模式；`RestartExitHold` 无接口；可用态/待打开无单测；实机验收缺项；关机取消未复位；精度/重复/行数 | 4.4/10.1 统一 D3D 合格+90% 规则与用例；4.2/6.2 `IsImmersiveShellChromeClass` 与 4 层 owner 数组入纯模块；6.2 快照增日志字段，5.4/5.6 日志边沿与计时；5.2 演示模式按表面暂停；4.7/6.2 `RestartExitHold` + 用例；5.1/6.2/10.1 可用态/展示/打开决策纯函数 + 用例；10.3 补启动/演示/最大化/单实例/关机取消/锁屏验收；清理重复类名与行数表述 |

### 14.3 第三轮评审（v3 → 无阻断/高风险，遗留中风险已全部修订）

| 专家 | 第三轮结论 | 遗留问题 | v4 修订落点 |
| --- | --- | --- | --- |
| Windows 平台与系统集成 | 附条件通过 | 冻结原因位与探针分流矛盾；`NOT_PRESENT` 被当负向导致锁屏退出抑制；启动期 `pending_open_` 丢失；反向退场基准时长未改用 `exit_shell_ms` | 4.1/4.4/4.7 区分状态机冻结原因位与实时 `session_occluding`，快照变化即发；`session_unavailable` 保持原抑制态并清退出计时；5.5/5.6 启动收尾统一结算待办；6.3 明确 `Start(Exit)`/`Reverse(→Exit)` 取 `exit_shell_ms × 剩余行程 × time_scale` |
| 交互架构与体验 | 附条件通过 | 5.6 抑制标记公式含 `Disabled`；启动偏好隐藏仍启 Guard；启动待办残留；反向退场与 `SlideOut` 剩余时长不一致；恢复场景过期回退未落实 | 5.6 标记条件改为 `new == Pending || Suppressed`；5.5 偏好隐藏启动保持 `Disabled`；`Pending→Suppressed` 无条件清待办并在启动收尾结算；5.2/6.3/7.1 `SlideOut` 取退场剩余时长并逐帧 `Refresh`；5.2/5.4/7.2 进入抑制清空岛体旧场景，新样本前保守令牌 |
| 可靠性与并发/生命周期 | 附条件通过 | 待打开请求 `Pending→Suppressed` 未无条件清除；启动期待打开丢失；抑制期 `session_occluding` 变化不通知；`WM_ENDSESSION(TRUE)` 模态中直接 `HardHide` | 5.5/5.6 无条件清待办、启动统一结算；6.2 Guard 新增 `OcclusionCallback` 独立于可用态；5.5/6.2 模态中只置硬隐藏延迟标志，收口再 `HardHide`，`HardHide` 同步置 `visible_=false` |
| 性能与资源治理 | 附条件通过 | 原因位冻结致 DDA 暂停失配；`Suppressed→Disabled` 在占用中重启 DDA；旧场景绕过 15s；退场基准时长；设备丢失广播可能重装重试定时器 | 4.4/5.2/6.2 实时 `session_occluding` + `OcclusionCallback` + `SyncBackdropProbe()`；Guard 待停用机制保持监测与暂停直到占用解除；5.2/5.4 清空场景；6.3 `entrance_timeline` 退场基时长与剩余时长；6.3 `ScheduleDeviceRetry` 跳过不可见/抑制窗口 |
| 测试与质量体系 | 附条件通过 | 反向退场时长矛盾；待打开/偏好纯决策不可测；实机验收缺禁动画/状态清理/观测判据；演示模式验证缺口；D3D 用例区分度不足 | 4.7/10.1 #9 明确退场基时长与缩放断言；5.1/6.2 `IslandOpenDecision` 含偏好与持久化标志 + 10.1 #8 全矩阵；10.3 增禁动画/残留状态/观测说明；10.1 #6 `session_occluding` 断言 + 10.2 演示模式走查；10.1 #2 拆分最大化装饰窗/非最大化装饰覆盖 95%/90% 精确边界 |

### 14.4 第四轮评审（v4 → 交互通过，其余中/高风险全部修订）

| 专家 | 第四轮结论 | 遗留问题 | v5 修订落点 |
| --- | --- | --- | --- |
| Windows 平台与系统集成 | 附条件通过 | 探针恢复/待停用仅凭单帧 `!session_occluding` 绕过 600ms 保持，瞬态负向提前重启 DDA | 5.1 新增纯函数 `CanResumeIslandProbe(settled, suppressed, session_occluding)`；5.2/5.6/6.2 暂停按实时 true 立即执行、恢复与待停用完成必须满足该门槛（可用态 `Clear` 确认）；10.1 #8 全组合断言 |
| 交互架构与体验 | 通过 | 无 | 保持 v4 交互与状态机规则不变 |
| 可靠性与并发/生命周期 | 附条件通过 | `BackdropProbe::SetPaused` 缺唤醒与等待谓词；`WM_ENDSESSION(FALSE)` 模态内恢复未纳管 | 6.3 明确 `SetPaused` 锁内改标志并 `notify_all`、等待谓词含 `!running_/!paused_/pending`、暂停先 `ResetDuplication`、恢复重置冷却；5.5/6.2 `restore_deferred_` 延迟恢复边沿与收口优先级；10.2 增走查项 |
| 性能与资源治理 | 附条件通过 | App 侧 `island_scene_` 未清零且非 Clear 可能回写旧样本；DPI/显示/设置回调仍触发动作；`Reverse` 内容时长未乘 `time_scale` | 5.2/6.2/6.3/7.2 App 抑制进入清零 `island_scene_`、非 Clear 下发无效样本/丢弃结果；6.2/6.3`OnDpiChanged`/`OnDisplayChange`/`OnSettingChange` 非活跃守卫；5.2/6.3/7.1/10.1 #9 明确反向内容基时长乘缩放 |
| 测试与质量体系 | 附条件通过 | `NOT_PRESENT` 纯函数与沿用值口径；`Start(Exit)` 169ms 与 `Reverse(Exit)` 144ms 区分；待停用/回调重入纯决策与断言；`RestartExitHold` 精确断言 | 10.1 #1 明确纯函数 `session_occluding=false` + 10.2 沿用走查；10.1 #9 区分 169ms/144ms/内容 ≤72ms + 10.2 反向传参与 SlideOut 对齐走查；5.1/10.1 #8 `CanResumeIslandProbe` 全矩阵；4.7/10.1 #7 `next_wake_ms == now + hold_ms`；10.2 回调重入走查 |

### 14.5 第五轮评审（v5 → 无阻断，剩余中风险全部修订）

| 专家 | 第五轮结论 | 遗留问题 | v6 修订落点 |
| --- | --- | --- | --- |
| Windows 平台与系统集成 | 附条件通过 | 5.5 `session_occluding` 变化行与 7.2 资源恢复仍写“为假恢复采样”，未套用 `CanResumeIslandProbe` | 5.5 行与 7.2 统一为：为假仅记录；须 `CanResumeIslandProbe` 成立或已确认 `Disabled` 无占用才 `SetPaused(false)`/`UpdateProbeState` |
| 交互架构与体验 | 附条件通过 | 待停用期间收到 Open 请求会被自动停用清待办；7.2 门槛不一致；探测异常快照未清 `session_occluding=false` | 5.5/5.6/6.2 新增 `CancelPendingDisable()`：Open 得到 AwaitPending/BeginProbe 时取消待停用；7.2 已同步；6.2/8 异常快照显式 `session_occluding=false` |
| 可靠性与并发/生命周期 | 附条件通过 | `BackdropProbe` 恢复时重置采样间隔/冷却未指明由工作线程执行，可能与在途采样竞争 | 6.3 明确 `SetPaused` 只改标志并唤醒；清队列/结果、`ResetDuplication`、恢复重置全部由工作线程持锁/独占完成；暂停置位后在途结果丢弃不投递；10.2 增走查 |
| 性能与资源治理 | 附条件通过 | 隐藏岛但 Dock 自适应可见时 Guard 停用导致全屏 DDA 未暂停；`WM_SETTINGCHANGE` 未过滤区域可反复重置保持并超采样预算 | 5.5/5.6/6.2/6.3/9 引入 `IslandMonitorNeeded()` 与 `SyncImmersiveGuardEnabled()`：`dock_visible && Adaptive` 时保持监测但不展示岛，全屏占用可暂停探针；4.6/5.5 仅 `WM_DISPLAYCHANGE` 及 `WM_SETTINGCHANGE(WorkArea/Display)` 经 100ms 合并触发探测/重置保持；10.2/10.3 补验证 |
| 测试与质量体系 | 附条件通过 | 第 15 章终审轮次表述过期；`EntranceSpec` 既有字段 `shell_delay_ms`/`content_exit_ms` 未表明保留 | 第 15 章改为终审通过表述；6.3 明确保留既有字段并按 `time_scale` 缩放；6.2/10.1 #9 口径一致 |

### 14.6 第六轮评审（v6 → Windows/性能通过，其余中/高风险全部修订）

| 专家 | 第六轮结论 | 遗留问题 | v7 修订落点 |
| --- | --- | --- | --- |
| Windows 平台与系统集成 | 通过 | 无 | 保持 v6 平台判定与接口不变 |
| 交互架构与体验 | 附条件通过 | `SyncImmersiveGuardEnabled` 重复调用会重置 `Pending`；启动期 Open 请求在 `Clear` 下绕过统一结算 | 6.2/5.6 `SetEnabled(true)` 幂等（已启用/待停用仅取消待停用，不重启不回落 `Pending`）；5.5 Open 行明确 `startup_phase_` 期间一律只记 `pending_open_`、不改偏好不展示 |
| 可靠性与并发/生命周期 | 附条件通过 | 异常终态后重新启用会复位快照停在 `Pending`；`BackdropProbe` 清队列/DDA/冷却全交工作线程持锁阻塞 UI 且暂停后旧结果可取 | 6.2/8 探针增 `failed` 终态，异常发布后 `SetActive(true)` 保留终态并立即收敛 `Clear`；6.3 `SetPaused` 仅锁内改标志、清有界 `pending_/results_` 并唤醒，DDA/冷却/采样全由工作线程独占，在途结果锁内检查丢弃 |
| 性能与资源治理 | 通过 | 无 | 保持 v6 监测与过滤策略不变 |
| 测试与质量体系 | 附条件通过 | `Suppressed→Disabled` 门槛误用当前状态参数；7.1 `SlideOut(0.45)` 单位误写；第 8 项打开决策断言不够逐项 | 5.1/5.2/5.4/5.5/5.6/6.2/7.2 全部改为基于最新快照 `snapshot.*` 调用 `CanResumeIslandProbe`；7.1 改为 `SlideOut(0.144s)`（`0.32s × 0.45`）；10.1 #8 补齐 Ignore/AwaitPending/BeginProbe/ShowAndExpand 与 `persist_preference` 逐项断言 |

### 14.7 第七轮终审结论

第七轮评审团成员结论：

| 专家 | 第七轮结论 | 说明 |
| --- | --- | --- |
| Windows 平台与系统集成 | 通过 | QUNS 映射、前台/所有者链几何判定、PMV2 物理像素、工作线程 WinEvent 钩子与代际/有界停止、关机取消路径一致，无阻碍实现的问题 |
| 交互架构与体验 | 通过（修订 1） | 第六轮 2 项闭合；补充 `SetIslandVisible(true)` 在 Guard 已因 Dock 监测启用且 `Clear` 时直接展示、`SetEnabled(true)` 仅在 `Disabled` 路径强制 `SetActive(true)`，已写入 5.5/6.2 |
| 可靠性与并发/生命周期 | 通过 | `failed` 终态不滞留 `Pending`；`SetPaused` 锁内改标志/清有界队列、DDA/冷却/采样由工作线程独占、在途结果锁内丢弃；无新竞态/死锁 |
| 性能与资源治理 | 通过 | 工作线程过滤与 100ms 合并（≤10Hz）、O(1) 查询、≤169ms 退场、7 枚定时器与设备重试清零、Render 隐藏早退、SetPaused 分工均可落地 |
| 测试与质量体系 | 通过（修订 2） | `SlideOut(0.144s)`、10.1 #8 逐项断言、单元测试与自动门禁闭合；`CanResumeIslandProbe` 在 5.5/5.6 两处统一为 `snapshot.*`，14.7 结论已回填 |

修订项：

1. 交互：5.5 补充 `SetIslandVisible(true)` 在 `Clear` 已确认时直接展示；6.2 明确仅 `Disabled→Pending` 路径强制 `SetActive(true)`，其余 `SetEnabled(true)` 幂等。
2. 测试：5.5/5.6 的探针门槛参数统一写成 `snapshot.settled / snapshot.suppressed / snapshot.session_occluding`，消除与当前状态参数的歧义；回填本轮结论。

**最终结论：专家评审团复审通过。** 方案无阻断、高风险或中风险遗留，准予在用户确认后进入编码阶段；编码阶段严格执行本文 5.3 静默清单、5.5/5.6 边界矩阵、10 章测试与走查门禁。

### 14.8 被否决备选方案

| 方案 | 否决理由 |
| --- | --- |
| 托盘/设置新增「游戏模式」手动开关 | 用户明确要求不增加手动入口，必须自动识别 |
| 仅拉长自动隐藏时间或缩小边缘条 | 不消除悬停、拖入、单实例唤起与媒体常驻干扰，治标不治本 |
| 仅调低窗口 `WS_EX_TOPMOST` 层级 | 普通全屏游戏仍会被覆盖或抢占输入，且桌面常驻语义被破坏 |
| 仅依赖 `QUNS_BUSY` | 多显示器与最大化窗口粒度不足，易误隐藏 |
| 进程白名单 / 游戏列表匹配 | 覆盖与误判均不可控，且无手动纠偏入口 |
| 透明点击穿透作为抑制 | 视觉仍覆盖游戏、帧与轮询仍运行，媒体胶囊与展开面板仍可见 |
| 将 `QUNS_NOT_PRESENT` 合并进同一通道 | 语义不同，恢复会重置自动隐藏/展开态并重播入场；改为否定门阻止误判 |
| 所有抑制原因一律全局暂停环境光探针 | 演示模式不遮挡 Dock，会冻结 Dock 采样并触发保守回退；按 `session_occluding` 分流 |

---

## 15. 待用户裁决

1. 退出抑制后的恢复保持时间：推荐 600ms（兼顾不闪烁与及时回归）；备选 400ms / 800ms。
2. 窗口化（未覆盖主显示器全屏）的游戏维持现有行为：推荐维持（不存在全屏占用与遮挡，避免与「不增加手动入口」冲突的误判）；备选需要额外的用户确认机制，本方案不采用。

> 本方案须经专家评审团终审通过并由用户确认后方可进入编码阶段。
