# 复制与截图联动提示 · 设计方案

> 状态：专家评审团复审通过，已按用户确认执行编码（文案简化为统一「已复制」/「已截图」；已删除 156↔176dip 横向呼吸，提示宽度恒 156dip）
> 性质：生产级设计方案（先评审，复审通过并经用户确认后方可进入编码）
> 适用范围：灵动岛在系统级复制（文本 / 图片 / 文件）与系统截图发生时的紧凑联动提示、徽记联动、自动隐藏唤醒与回隐
> 硬性约束：不新增任何手动入口、托盘菜单项或偏好开关，必须全自动；非展开形态

---

## 1. 目标与范围

### 1.1 目标

当用户在任意应用复制内容或完成系统截图时，灵动岛以「紧凑提示形态」（保持胶囊高度，不展开面板）给出即时、克制、可辨识的结果反馈，并让品牌徽记与提示文案由同一张节拍表驱动：

- 复制成功（文本 / 图片 / 文件统一）：紧凑胶囊内显示「已复制」，徽记完整复现一次胶囊按压效果。
- 截图完成：紧凑胶囊内显示「已截图」，徽记完整复现一次胶囊按压效果；双通道按像素哈希与事件时间去重。
- 自动隐藏后：壳体完整滑出、再呈现提示，提示结束后若无用户交互则自动收回顶端边缘条。
- 已展开 / 悬停速览：不改几何、不收起面板；用户交互优先级始终高于提示。
- 历史数据、回填、隐私排除项与自身复制：严守静默边界，不产生误导性提示。

### 1.2 验收判据

| 编号 | 判据 | 标准与验证方式 |
| --- | --- | --- |
| A1 | 复制反馈时延 | 稳定 Compact 下：通知在剪贴板捕获的 UI 线程分支同步产生并进入入场（不等待落盘 / 哈希 / 缩略图）；主文在入场起点后 0.22s 内完全可读。代码事实 + 静态审查 S10；感知时延标为待手工验收 |
| A2 | 截图反馈时延 | 截图通知在截图管线识别成功时入队（剪贴板通道先于固定文件、文件夹通道在解码成功并新鲜时），首个消息回合即进入入场；主文在入场起点后 0.22s 内完全可读。代码事实 + 静态审查 S10；端到端时延标为待手工验收 |
| A3 | 非展开形态 | 提示全程与 Compact 同几何：宽恒 156dip、高恒 36dip、圆角恒 18dip，不做 156↔176dip 横向伸缩；不出现播控键、页签、列表、面板控件；单测断言 |
| A4 | 自动隐藏唤醒 | 边缘条态收到信号：首帧启动壳体下滑（0.30s）；`dock_hidden_ ≤ 0.25`（SmoothStep 反解约 0.202s，位移 11.5dip，品牌顶部距屏幕顶余量 1.5dip）后触发手势与入场；约 0.42s 完全可读；无交互时退场结束后自动收回 0.46s；单测裁决 + 静态审查 |
| A5 | 徽记联动 | 复制或截图到达后完整复现一次当前胶囊按压效果：按下瞬间点击脉冲 `Pulse(0.95)` + 保持 Pressed 形态 0.12s + 释放回弹；展翅峰值 >0.37、收翅下沉 < -0.2；单测以 60fps 断言自动复现与手动按下/保持/释放逐帧能量一致；文案揭示窗口由独立手势表导出 |
| A6 | 去重与静默 | 双通道同一次截图只提示一次（像素哈希 + 事件时间 8s 窗 + 近期 16 条记录）；启动补扫、索引重建、历史条目、旧文件移入不提示；排除格式 / 自身复制零外部提示；后台失败必有回退且恰一条通知；单测 + 静态审查 |
| A7 | 连续事件 | 同文案重复：延长停留，距上次手势 ≥0.30s 触发可见复拍；异文案：旧字从当前实际 alpha 在 0.08s 内退净，新字随后揭示，零重叠；退场途中新信号从当前退场帧反向接续（宽、常驻、旧字 alpha 连续，不闪回、不缩宽）；单测 + 静态审查 |
| A8 | 状态安全 | 展开面板不收起、不形变；悬停速览优先接管且信号经快照淡出、无硬切；拖出模态循环零重绘零重入；退出流程、托盘关闭、未来沉浸抑制不弹出；纯逻辑真值表 + 静态审查清单 |
| A9 | 性能 | 稳定停留期无周期重绘（轮播与媒体时间线冻结并补偿相位，徽记手势最晚 0.56s 收敛）；不新增轮询定时器与线程；单测验证手势收敛返回 false + 静态审查 S13 |
| A10 | 减少动效 | 无宽度过渡、无位移、无振翅；紧凑胶囊内静态显示完整文案 1.50s 后收回，收尾由 `kFeedbackTimer` 同步执行，不依赖帧循环；单测采样 + 静态审查 |
| A11 | 质量门禁 | Release 构建零警告；现有全部单测不回归；`RunSignalTests()` 覆盖 9.1 全部规则；不执行实机运行验证；A1/A2 端到端时延与 9.5 手工清单标注为未执行 |

### 1.3 非目标（明确不做）

- 不新增第四种交互态或可点击控件：`IslandState` 仍为 Compact / Peek / Expanded；紧凑提示是 Compact 下的瞬态呈现形态。
- 不改现有三态几何、悬停展开意图计时（160ms）、关闭面板命中模型、列表布局、右键菜单与媒体控制。
- 不改剪贴板历史、截图库的存储格式、索引版本、容量与淘汰策略。
- 不新增托盘菜单项、偏好键、快捷键或用户可配置项。
- 不实现「全屏 / 游戏沉浸抑制」本身；只预留其接入契约（见 6.4）。
- 不在提示里显示复制文本、文件名列表或缩略图。
- 不修改徽记位图、品牌色、字体族与主题令牌取值。
- 不引入多语言层：仓库现有灵动岛文案均为硬编码中文常量，本方案沿用。

---

## 2. 现状与差距（证据）

| 位置 | 事实 | 差距 |
| --- | --- | --- |
| `src/ui/island/island_window_data.cpp:92-115` | `OnClipboardChanged` 只做列表收敛与重绘 | 系统复制无联动 |
| `src/ui/island/island_window_data.cpp:117-153` | `OnScreenshotsChanged` 只在复制回写失败时 `ShowToast` | 新截图入库无联动 |
| `src/ui/island/island_window.cpp:552-565`、`island_window_draw.cpp:485-500` | `ShowToast` 只在 `DrawHeader`（Expanded）绘制 | 无法承载非展开提示 |
| `src/platform/clipboard/clipboard_history.cpp:520-541` | `Capture` 同步识别；`HasOwnCopyMarker`、`CanIncludeContent` 命中即返回；`CaptureFiles() || CaptureText() || CaptureImage()` 存在队列满回落 | 具备隐私 / 自身闸门；需单点槽位防一次更新双通知 |
| `src/platform/clipboard/clipboard_history.cpp:699-702,779-784,1123-1128` | 图片保存 / 解码失败分支直接 return 不通知；`Clear()` 空表早退不递增代际 | 无消息驱动会让回退通知滞留；清空后幽灵通知风险 |
| `src/platform/capture/screenshot_store.cpp:242-331` | 启动补扫与目录监听共用 `AdoptFolderScreenshot`，无来源区分 | 历史截图会被误报 |
| `src/platform/capture/screenshot_store.cpp:487-580` | 固定失败直接返回；文件夹尺寸失败回退缩略图尺寸 | 双通道重复 / 静默漏报 / 虚假分辨率 |
| `src/platform/capture/screenshot_store.cpp:119-132`、`screenshot_index.cpp:161-183` | 判定分散，`MatchesAnyMonitor` 在调用线程枚举显示器 | 无法单源、存在并发枚举 |
| `src/ui/core/motion/logo_motion.cpp:47-181`、`painter.cpp:46-50,684-708` | 仅 `Pulse` 脉冲；`upper_spread = 0.81·E`，`< 0.3dip` 不展翅 → 需 E > 0.37；二拍速度叠加在 0.12s 间隔下退化 | 缺绝对能量包络与相位绑定 |
| `src/ui/island/island_window.cpp:387-436`、`island_window_input.cpp:459-662,735-827` | 隐藏纯时间驱动；悬停巡检 / 意图计时布防后会自动进 Peek；`SetDockHidden` 目标相同即早退（`:415-417`） | 需独立唤醒通道并隔离悬停触发，且强制重启时长 |
| `src/ui/island/island_layout.cpp:335-352` | Compact 命中按 156dip 判定 | 176dip 两侧 10dip 死区 |
| `src/ui/island/island_window_drag_out.cpp:58-94` | 拖出期间停帧禁重入，收尾恢复 | 新提示须遵守同一纪律 |
| `src/ui/core/window/composited_window_animation.cpp:192-201` | `OnFrame` 返回 false 即 `StopFrames()` | 停留停帧后必须由定时器正确切入退场并重启帧循环 |
| `src/ui/core/render/painter.cpp:844-867` | `PushOpacity` 不可嵌套且失败静默 | 交叉淡化不得依赖嵌套不透明度层 |
| `src/ui/island/island_window.cpp:239-268` | `SetState` 立即把 `state_` 置为 next | 接管快照分派不能以 `state_ == Compact` 为前提 |
| `src/ui/island/island_window_draw.cpp:180-212` | `DrawPeekMorph` 硬编码 `compact.width=156` 计算 `x_offset` 与品牌锚点 | 从 176 宽接管时无媒体锚点会漂移 10dip |
| `src/app/app.cpp:896-913,1025-1038` | 变更先 `ApplyPendingResults` 再通知；退出错峰 60ms 内窗口仍 `Shown` | 可零新增消息号复用；退出需显式闸门 |
| `src/ui/island/island_window.cpp:523-550`、`island_window_input.cpp:844-871` | 反馈只有一个统一截止定时器 `kFeedbackTimer` | 相位截止并入该调度器 |

---

## 3. 设计原则

1. **单一事实源**：剪贴板复制通知由剪贴板采集链路产生；截图通知由截图库统一产生并按像素哈希去重；界面只消费结构化通知。
2. **反馈与持久化解耦**：提示表达「复制 / 截图已经成立」这一事实，不等待落盘、哈希与缩略图；后台失败不撤回提示，但必须落日志并在信号归属失败时明确回退，不允许静默漏报；每次剪贴板更新恰一条通知。
3. **同一张节拍表**：徽记能量包络与文案揭示窗口来自同一手势规格；单测驱动真实 `LogoMotion::Step` 校验峰值与时刻落入揭示窗口，任一侧改动都会使测试失败。
4. **非展开优先**：提示只使用 Compact 高度内的紧凑形态，绝不主动推进 Peek / Expanded；用户交互（悬停、点击）优先接管，接管以冻结快照交叉淡化，不硬切、不跳回、不在二次形变中丢内容。
5. **可中断且不跳变**：入场、退场、唤醒、回隐、换字、退场中再入，全部用同一套「接续起点 + 分段采样」表达，从当前宽度、常驻透明度、文案实际 alpha 与徽记能量接续。
6. **静默是功能**：启动补扫、历史数据、隐私排除格式、自身复制、托盘明确关闭、应用退出、未来沉浸抑制，一律不弹。
7. **隐私最小化**：提示只显示动词与对象类别 / 数量 / 分辨率；日志不新增任何内容字段。
8. **最小改动与结构预算**：平台层只新增纯数据通知与纯规则；窗口编排独立成文件；纯逻辑以无窗口依赖头文件承载并被测试目标直接编译；不撞同层 20 文件阈值，不越 1200 行超载线。

---

## 4. 事件模型与事实源

### 4.1 纯数据契约（`src/platform/capture/capture_notice.h`，新增，头文件即契约）

```cpp
namespace gw {

enum class CaptureKind {
    Text,        // 外部文本复制
    Image,       // 外部图片复制（非系统截图的剪贴板图片，或截图库接管失败的回退）
    Files,       // 外部文件复制（CF_HDROP）
    Screenshot,  // 系统截图（剪贴板通道或截图文件夹通道）
};

struct CaptureNotice {
    CaptureKind kind{CaptureKind::Text};
    std::uint64_t captured_ms{0};  // 动作发生时刻（Unix 毫秒，用于新鲜度与跨通道去重）
    int count{0};                  // Files：文件数量
    int width{0};                  // Screenshot：原始宽（未知为 0）
    int height{0};                 // Screenshot：原始高（未知为 0）
    std::uint64_t dedupe_hash{0};  // Screenshot：像素哈希
};

// 每次剪贴板更新只选定一个槽位：文件（已解析出 ≥1 路径）> 文本 > 可读 DIB / 有效 PNG
enum class ClipboardSlot { None, Files, Text, Image };
struct ClipboardGateInput {
    bool excluded{false};         // !CanIncludeContent()
    bool own_copy{false};         // HasOwnCopyMarker()
    bool has_parsable_files{false}; // CF_HDROP 且实际解析出 ≥1 路径
    bool has_text{false};           // 已读取并校验：非空且 HasVisibleText 为真
    bool has_readable_dib{false};
    bool has_valid_png{false};      // 签名与 IHDR 校验通过（PngSizeFromBytes 成功）
};
inline ClipboardSlot SelectClipboardSlot(const ClipboardGateInput& input);

// 校验 PNG 签名与 IHDR，解析大端宽高；短数据、坏签名、非 IHDR、0 或超上限（32768）返回 false
inline bool PngSizeFromBytes(const std::uint8_t* data, std::size_t size, int* width, int* height);

}  // namespace gw
```

`capture_notice.h` 中自由函数必须显式 `inline`；`SelectClipboardSlot` / `PngSizeFromBytes` 由 `signal_tests.cpp` 直接单测。

### 4.2 文案语法（`FormatSignal`）

| 信号类型 | title（BodyStrong 13 semibold，`IslandPalette::success`） | detail |
| --- | --- | --- |
| 文本复制 | 已复制 | 空 |
| 图片复制 | 已复制 | 空 |
| 文件复制 | 已复制（`N ≤ 0` 不产生通知） | 空 |
| 系统截图 | 已截图 | 空 |

- 按用户确认简化：复制文本 / 图片 / 文件统一只显示「已复制」，系统截图只显示「已截图」，不显示数量、分辨率、文件名或任何复制内容；展开面板页头右侧可用宽为 **80dip**（`island_layout.cpp:140-146` 计算：`segmented.right + 8 = 310` 到 `content.right - 14 = 390`），只放 title（「已复制」约 33dip）。
- 不使用 emoji、不新增图标资源；错误语义沿用既有状态红文字，不新增底色框与错误图标；不展示复制内容。

### 4.3 剪贴板信号生成（`ClipboardHistory`）

**单点槽位与单条通知**：

1. `Capture()` 在 `OpenClipboard` 后读取 `ClipboardGateInput`，用 `SelectClipboardSlot` 选定唯一槽位（文件 > 文本 > 可读 DIB > 有效 PNG）；**选定后不再回落**。
2. 每个被接受的剪贴板事件恰产生一条通知：`Files` / `Text` 在 UI 线程读取校验成功即入队 `notices_` 并 `PostMessage(kClipboardChanged)`；`Image` 按候选协议在「UI 提示」「截图库接管」「后台回退」三条互斥路径中择一。
3. 后台队列满或保存 / 解码失败不撤回已发提示；只记既有 Warn。

| 槽位 | 入队条件 | 通知 | 备注 |
| --- | --- | --- | --- |
| 排除 / 自身复制 | `excluded || own_copy` | 无 | 与现有 `CanIncludeContent()` / `HasOwnCopyMarker()` 一致 |
| `Files` | 解析出 ≥1 路径（新增或重复命中都算新一次复制） | `{Files, count}` | 现有 UI 线程同步路径；`has_parsable_files` 为真才选该槽 |
| `Text` | 非空且 `HasVisibleText` | `{Text}` | 队列满不再回落图片 |
| `Image` | 负载合法 | 候选且截图库接管：无剪贴板通知；否则 `{Image}`（候选的失败回退见下） | 候选判定在 UI 线程一次完成（4.5） |

**截图候选归属协议（覆盖所有失败路径，无静默、无重复）**：

- `ClipImageObserver` 返回 `bool`，语义为「截图库是否接管该图片的信号归属」；`App::Run` 观察者 lambda 直接返回 `screenshots_.ObserveClipboardImage(observation)`（`app.cpp:496-507`）。
- **回退只由截图候选触发**：非候选图片的 `{Image}` 已在 UI 线程入队，后台无论成败都不再补发。
- 候选图片（UI 已抑制 `{Image}`）的后台任务路径：

| 路径 | 处理 | 通知 |
| --- | --- | --- |
| 任务提交队列满 | UI 线程直接入队回退 `{Image}` + 既有 Notify | 剪贴板 `{Image}` |
| 保存 PNG 失败 / 解码缩略图失败 | 在返回前向 `Impl::fallback_notices` 推入 `{Image, generation}` 并 **`PostMessage(kClipboardChanged)`** 后返回 | 剪贴板 `{Image}`（下一次 `ApplyPendingResults` 排水） |
| 无观察者 / 观察者返回 false | 推入 `fallback_notices` 并 `PostMessage(kClipboardChanged)` | 剪贴板 `{Image}` |
| 观察者返回 true | 截图库已登记 `PendingSignal{Screenshot}` 并 Post；剪贴板不再发任何通知 | 截图库 `{Screenshot}` |

- **generation 的来源**：后台任务在提交时由 UI 线程捕获 `generation = capture_generation_` 并随 lambda 值传递（与既有 `captured.generation` 同源）；`fallback_notices` 使用该值写入，工作线程不跨线程读取 `capture_generation_`。

- 截图库 `ObserveClipboardImage` 接受 `observation.screenshot_candidate` 与 UI 端算好的原始宽高，不再自行做进程 / 显示器判定；判定通过即先在既有互斥下登记截图通知、`Post()`，随后尝试固定文件：成功则将 `PendingEntry` 入 `pending` 并**再次 `Post()`**（确保 UI 排水时文件存在性检查通过；首次 Post 仅可能提前消费到通知，`PendingSignal` 只入队一次不重复提示），固定失败只记日志，两种结果都返回 `true`、不回退不撤回。

**通道与线程归属**：

- `ClipboardHistory::notices_`：UI 线程独占写读，`TakeCaptureNotices()` 取走即清空。
- `Impl::fallback_notices`：工作线程在既有 `impl_->mutex` 下写入（带 generation），`ApplyPendingResults` 在 UI 线程同锁排水并逐条比对 `capture_generation_`，通过者移入 `notices_`。
- `Clear()` 首行**无条件** `++capture_generation_`、锁内清 `fallback_notices`、清 `notices_`，且不因 `entries_.empty()` 提前返回（保留原有条目清理逻辑在代际之后）。

### 4.4 截图信号生成（`ScreenshotStore`）

| 来源 | 线程与位置 | 是否提示 | 规则 |
| --- | --- | --- | --- |
| 剪贴板通道 | 剪贴板工作线程调观察者，`ObserveClipboardImage` 入队 | 是（实时） | 信任 `screenshot_candidate`；先在既有互斥下登记 `PendingSignal{notice, generation, live=true}` 并 `Post()`，再尝试固定文件并返回 `true`；固定失败仅记日志 |
| 文件夹监听通道 | watcher 线程收到目录事件时记录 `event_ms`，随任务传给 `AdoptFolderScreenshot(live=true, event_ms)` | 是（实时） | 解码、固定文件成功，且 `IsFreshScreenshotWrite(文件最后写入 ms, event_ms, 15000)` 通过；通知尺寸取 `ReadFileSize` 原图尺寸，失败记 0（meta 保持既有可序列化规则，不冒用缩略图尺寸） |
| 启动补扫 | `Start` 内既有扫描提交 `AdoptFolderScreenshot(live=false, 0)` | 否 | 条目照常入库，`live=false` 永不产生通知 |
| 索引加载 / 重建 | `LoadIndex` / `RebuildIndexFromFiles` | 否 | 不经过通知队列 |

**新鲜度判定（纯函数，规则明确）**：

- `IsFreshScreenshotWrite(write_ms, event_ms, window_ms)`：当 `write_ms` 落在 `[event_ms - window_ms, event_ms + 2000]` 内时为真；即文件写入早于事件不超过 15s，允许最多 2s 的时钟 / 文件系统未来偏移；超前超过 2s 视为异常时间并拒绝。边界：`event-15000` / `event-15001`、`event+2000` / `event+2001` 均写入单测。

**去重（近期多记录 + 事件时间）**：

- 常量：`kScreenshotNoticeCoalesceMs = 8000`，`kScreenshotFileFreshMs = 15000`。
- `ScreenshotSignalHistory`（`screenshot_index.h`，上限 16 条 `{hash, event_ms}`）；`ShouldAcceptScreenshotNotice(history, hash, event_ms, window_ms)`：仅当不存在同哈希且 `|event_ms - seen.event_ms| ≤ window_ms` 的记录时接受并登记，超容量淘汰最旧。
- 基于通知自身事件时间（剪贴板捕获时刻 / watcher 事件时刻），不依赖 UI 排水时刻；A(0) → B(2s) → A(6s) 仍抑制 A；8s 后同画面再次截图正常提示。
- 仅接受者写入历史；`Clear()` **无条件**递增 `generation`、清空待处理通知与去重历史（即使条目为空）。
- **代际捕获与清空**：代际必须在任务提交/事件发生时快照，不允许工作线程完成时再读全局值。文件夹监听在收到目录事件时与 `event_ms` 同步快照 `generation` 并传入 `AdoptFolderScreenshot(..., generation)`；剪贴板路径由宿主注入截图库代际回调，`ClipboardHistory` 界面线程提交图片任务时捕获 `screenshot_generation`，经观察透传给 `ObserveClipboardImage`。`ScreenshotStore::Clear()` 在同一互斥区内递增 `generation` 并清空 `pending_signals`；`ApplyPendingResults` 用单一当前代际同时过滤通知与条目，保证清空前的旧任务既不复现条目也不产生幽灵提示。

**通道与线程归属**：

- `Impl::pending_signals` 工作线程在既有 `impl_->mutex` 写入；`ApplyPendingResults` 在 UI 线程加锁排水：代际过滤、`live` 过滤、去重，接受者追加到 UI 线程独占的 `notices_`；`TakeCaptureNotices()` UI 线程取走即清空。不新增锁、不新增线程。

### 4.5 共享判定与显示器快照

- 删除 `screenshot_store.cpp:119-132` 私有 `MatchesAnyMonitor`；`screenshot_index.h/.cpp` 新增：
  - `struct MonitorSize { int width; int height; };`
  - `std::vector<MonitorSize> EnumerateMonitorSizes();`（仅 UI 线程查询单屏与并集尺寸）；
  - `bool MonitorSizesMatch(const std::vector<MonitorSize>& sizes, int width, int height);`（纯函数）。
- `ClipboardHistory` 持有 `monitor_sizes_` 快照：**`Start()` 内（注册监听前、UI 线程）调用一次 `RefreshMonitorSizes()` 初始化**；`App` 在 `WM_DISPLAYCHANGE` 分支再调用 `clipboard_.RefreshMonitorSizes()`（`app.cpp:872-875`）。
- 截图候选 = `IsScreenshotClipboardSource(producer, owner_class, MonitorSizesMatch(monitor_sizes_, w, h))`，只在 UI 线程判定一次并透传给观察者；工作线程不再枚举显示器，不存在并发查询。
- 文件夹通道新鲜度以 watcher 事件时间为基准，不受 worker 排队影响；`FileLastWriteUnixMs(path)` 在工作线程读文件属性。

### 4.6 自身复制与失败反馈

| 场景 | 行为 |
| --- | --- |
| 展开面板内复制剪贴板 / 截图卡片成功 | 沿用行内「已复制」绿色反馈；触发 `LogoMotion::Press` 复现一次按压（页头徽记可见）；不弹紧凑提示、不追加页头 toast |
| 自身复制失败 | 沿用 `ShowToast("复制失败", false)`；不触发手势 |
| 外部信号到达时处于展开面板 | `failure_toast_active`（`!toast_text_.empty() && !toast_success_ && toast_until_ > now`）为真 → **HeaderGestureOnly**（仅手势，不覆盖失败提示）；`drop_active_` → **DropInDrop**；否则 **HeaderToast**（`ShowToast(title, true)` + 手势） |
| 外部信号到达时处于悬停速览 / 拖出模态循环 / 入场形变 | 写入待呈现槽（见 5.4），不绘制不刷新 |
| 外部信号到达时处于提示退场 | 从当前退场帧反向接续新入场（见 5.4 / 5.6），不间隔、不闪回 |

---

## 5. 呈现体系（视觉与动效）

### 5.1 紧凑提示形态几何与布局

| 字段 | Compact | 紧凑提示形态 | 说明 |
| --- | --- | --- | --- |
| 宽度 | 156dip | 156dip | 保持 Compact 宽度，不做左右伸缩 |
| 高度 | 36dip | 36dip | 不变 |
| 圆角 | 18dip | 18dip | 不变 |
| 表面 | 透明玻璃壳体 + 发丝边 | 完全一致 | 不加底色、模糊、阴影、发光 |

内容盒（相对胶囊内容左缘，高 36dip，单位 dip）：

```
┌───────────────────────────────────────────────────────────────┐
│  [徽记 18]   已复制                                   文本     │
│   x=14/12    x=43/41（BodyStrong 13 成功色）          右缘 x=160（Micro 10 三级色）│
└───────────────────────────────────────────────────────────────┘
```

- 徽记锚点与当前 Compact 驻留态**完全同源**（`island_window_draw.cpp:191-198`）：有媒体常驻 `x = 14`，无媒体空闲 `x = 12`，尺寸 18、垂直居中 → 零锚点跳变。
- 主文起点 `x = 锚点 + 18 + 11`（43 / 41）；成功色 `IslandPalette::success`（`theme.cpp:410-422`）。
- 辅文右对齐，右缘 `x = 160`（右内边距 16），左界不得侵入主文右缘 + 6dip；`TextStyle::Micro`，`text_tertiary`，`ellipsis=true` 兜底；合法文案最大宽约 57dip。
- 文案按用户确认简化为仅主文「已复制 / 已截图」，detail 恒为空，辅文槽位保留但不绘制；主文按用户要求放在胶囊右侧并右对齐（右内边距 28dip，避免贴边），左侧仅保留徽记。
- 不显示进度条、倒计时、高亮边框、角标、第二个图标。
- 始终按 `SurfaceRole::IslandCapsule` 解析令牌（`island_window_data.cpp:211-225`），三套主题一致生效。

### 5.2 时间线令牌与统一采样模型

> 变更（用户确认）：已删除 156↔176dip 宽度呼吸设计；提示全程保持 Compact 宽度 156dip，不再修改 `metrics_.width`，`SignalFrame.width_t / SignalActiveInput.width_from_t` 已移除，`enter_elapsed` 更名为 `enter_elapsed`，`kSignalEnterGeometrySeconds` 更名为 `kSignalEnterSeconds`；`base_width`、`surface_width/height/radius` 命中覆盖与 `PeekCompactBrandVisualX` 一并删除；接管 B 路径仍保留 `SignalSnapshot.layout_width` 冻结，防止面板展开时旧画面横移。

**核心修正**：文案揭示、换字、退场中再入全部由同一个分段采样接口 `SampleSignalActive` 表达，不再存在「Entering 结束切 Hold 时 alpha 跳变」「换字旧文从 1 开始」「退场中无法接续」三类缺口。

| 令牌（`island_signal.h`） | 值 | 说明 |
| --- | --- | --- |
| `kSignalWakeDockSeconds` | 0.30f | 隐藏态唤醒下滑（专用，快于用户唤出 0.40s，仍 `SmoothStepUnit`） |
| `kSignalWakeRevealAt` | 0.25f | `dock_hidden_ ≤ 0.25`（位移 11.5dip，品牌顶距屏幕顶 1.5dip）时进入 Entering；反解时间约 0.202s |
| `kSignalEnterSeconds` | 0.34f | 入场最短停顿（宽度不变，仅作为文案揭示节奏下限） |
| `kSignalHoldSeconds` | 1.50f | 文案全部落定后的稳定停留 |
| `kSignalExitSeconds` | 0.24f | 文案退场时长（宽度不变） |
| `kSignalResidentOutSeconds` | 0.08f | 常驻内容让位窗口 |
| `kSignalTitleStart / End` | 0.08f / 0.22f | 主文揭示（位移 +5→0） |
| `kSignalDetailStart / End`（Copy） | 0.14f / 0.26f | 复制辅文（位移 +4→0） |
| `kSignalDetailStart / End`（Screenshot） | 0.30f / 0.44f | 截图辅文（对齐第二拍峰值 0.40s） |
| `kSignalSwapOutSeconds` | 0.08f | 换字 / 退场再入时旧文案退净 |
| `kSignalRepeatGapSeconds` | 0.30f | 同文案重复触发复拍的最小间隔 |
| `kSignalPendingMaxSeconds` | 1.20f | 待呈现槽保鲜上限 |
| `kSignalHandoffOutSeconds` | 0.12f | 接管快照文字淡出时长（1→0） |
| `kSignalHandoffResidentDelay / Duration` | 0.12f / 0.16f | 接管后常驻内容渐入窗口 [0.12, 0.28]（与快照零重叠） |

**采样输入与输出**：

```cpp
struct SignalFrame {
    float resident_alpha{0.0f};    // 常驻 Compact 内容不透明度
    float prev_title_alpha{0.0f};  // 换字 / 退场再入时的旧主文（仍绘制旧字符串）
    float prev_detail_alpha{0.0f};
    float prev_title_shift{0.0f};  // 当前帧旧主文位移，dip（elapsed=0 时等于换字/反转瞬间的实际位移，随后向 -3dip 插值）
    float prev_detail_shift{0.0f}; // 当前帧旧辅文位移，同上
    float title_alpha{1.0f};       // 当前主文
    float detail_alpha{1.0f};
    float title_shift{0.0f};
    float detail_shift{0.0f};
};

struct SignalActiveInput {
    float enter_elapsed{0.0f};       // 自入场起点（新入场或退场反转起点）
    float resident_from_alpha{1.0f}; // 入场起点常驻不透明度
    float text_elapsed{0.0f};        // 自当前文案揭示起点（正常=enter_elapsed；换字/反转=now - text_started）
    float prev_title_alpha{0.0f};    // 换字瞬间旧主文实际 alpha（正常为 0）
    float prev_detail_alpha{0.0f};   // 换字瞬间旧辅文实际 alpha（正常为 0）
    float prev_title_shift{0.0f};    // 换字瞬间旧主文实际位移，dip（正常为 0）
    float prev_detail_shift{0.0f};   // 换字瞬间旧辅文实际位移，dip（正常为 0）
    CaptureKind kind{CaptureKind::Text};
    bool animate{true};
};
SignalFrame SampleSignalActive(const SignalActiveInput& in);
SignalFrame SampleSignalExit(float elapsed, const SignalFrame& start, bool animate);
float SignalSettleSeconds(CaptureKind kind);     // Copy 0.34 / Screenshot 0.44
bool SignalActiveSettled(float enter_elapsed, float text_elapsed, CaptureKind kind);
float SignalEnterTotalSeconds(float text_start_offset, CaptureKind kind); // max(0.34, offset + detail_end)
float SignalHandoffOverlayAlpha(float elapsed);   // 1 - SmoothStepUnit(elapsed / 0.12)
float SignalHandoffResidentAlpha(float elapsed, float start_resident_alpha);
                                                  // max(start_resident_alpha, SmoothStepUnit((elapsed - 0.12) / 0.16))
```

**`SampleSignalActive` 曲线**：

| 元素 | 曲线 | 说明 |
| --- | --- | --- |
| 几何 | 恒定 156×36×18dip | 不做宽度伸缩 |
| 常驻内容 | `resident_from_alpha · (1 - SmoothStepUnit(min(1, enter_elapsed / 0.08)))` | 0.08s 退净，早于主文 0.08s 起点，零重叠 |
| 旧主文 / 辅文 | `prev_alpha · (1 - out)`、`prev_shift + (-3 - prev_shift) · out`，其中 `out = SmoothStepUnit(min(1, text_elapsed / 0.08))` | 从换字瞬间实际 alpha 与位移起步，位移连续不跳到 -3dip；0.08s 归零 |
| 新主文 | `SmoothStepUnit((text_elapsed - 0.08) / 0.14)`，位移 `(1 - progress) · +5dip` | 窗口 [0.08, 0.22]；旧文 0.08s 归零，零重叠 |
| 新辅文 | 复制 `SmoothStepUnit((text_elapsed - 0.14) / 0.12)`；截图 `SmoothStepUnit((text_elapsed - 0.30) / 0.14)`，位移 `(1 - progress) · +4dip` | 窗口 [0.14, 0.26] / [0.30, 0.44] |

- **正常入场**：`enter_elapsed = text_elapsed = elapsed`，`resident_from_alpha = 1`，`prev_* = 0`；宽度全程保持 156dip。
- **阶段完成条件**：`SignalActiveSettled(enter_elapsed, text_elapsed, kind)` = `enter_elapsed ≥ 0.34 && text_elapsed ≥ detail_end(kind)`（`detail_end` 对两种内容均 ≥ `title_end`）。因此 **Entering 阶段持续 `SignalEnterTotalSeconds(text_start_offset, kind)`**（正常：Copy 0.34 / Screenshot 0.44），进入 Holding 时常驻 0、主辅文均精确为 1，无接缝跳变。`hold_until = enter_started + SignalEnterTotalSeconds(text_start_offset, kind) + 1.50`。
- **换字（Entering / Holding 期间异文案）**：保留 `enter_elapsed` 继续计数（几何不重启）；`text_started = now`，`text_start_offset = now - enter_started`；`prev_title_alpha / prev_detail_alpha / prev_title_shift / prev_detail_shift` 取换字瞬间已渲染帧的实际值（旧文位移从当前值线性过渡到 -3dip，不瞬跳）；新文案按 `text_elapsed` 窗口重新揭示；`hold_until = enter_started + SignalEnterTotalSeconds(text_start_offset, new_kind) + 1.50`；触发新手势。
- **同文案重复**：不改文案与 alpha；`hold_until = max(hold_until, now + 1.50)`；距上次手势 ≥0.30s 触发 `Repeat` 复拍；不足只延长。
- **退场中再入（`ResumeFromExit`）**：取当前退场帧 `E = SampleSignalExit(exit_elapsed, exit_start, animate)` 作为起点：`resident_from_alpha = E.resident_alpha`、`prev_title_alpha = E.title_alpha`、`prev_detail_alpha = E.detail_alpha`、`prev_title_shift = E.title_shift`、`prev_detail_shift = E.detail_shift`；置新通知、`enter_started_ = now`、`text_started_ = now`（`text_start_offset = 0`）、`enter_elapsed = text_elapsed = 0`、阶段切回 Entering、触发新手势；`hold_until = now + SignalSettleSeconds(kind) + 1.50`。`elapsed = 0` 帧：常驻透明度、旧文案字符串 / alpha / 位移与退场帧逐项相等（新文案 alpha 为 0、位移 +5/+4 但不可见），像素级连续；0.08s 旧字退净（位移平滑到 -3dip）后新字揭示；宽度恒 156dip。同文案在退场中到达也走同一路径。单测覆盖退场 0.02s（旧主文/辅文均非零）、0.10s、0.20s（常驻非零）三个起点。
- **稳定退场 `SampleSignalExit`**（`u = elapsed / 0.24`，初值取传入 `start`，稳定时 start 为 `{resident=0, title=1, detail=1}`）：
  - `title_alpha = start.title_alpha · (1 - SmoothStepUnit(min(1, u / 0.42)))`（0.101s 退净）
  - `detail_alpha = start.detail_alpha · (1 - SmoothStepUnit(min(1, u / 0.36)))`（0.086s 退净）
  - `resident_alpha = start.resident_alpha + (1 - start.resident_alpha) · SmoothStepUnit(clamp((u - 0.45) / 0.55, 0, 1))`（0.108s 后才回归，与文案零重叠）
  - `prev_* = 0`，`title_shift = detail_shift = 0`；末帧收敛到 `{0, 1, 0, 0}`。
- **减少动效（`animate=false`）**：`SampleSignalActive` 返回即时常量 `{width_t=1, resident=0, prev=0, title=1, detail=1, shifts=0}`；`SampleSignalExit` 返回 `{0, 1, 0, 0}`；进入时 `hold_until_ = now + 1.50`（不叠加 settle），由 `kFeedbackTimer` 回调同步执行退场收尾，不依赖帧循环。

**换字零重叠证明**：任何换字瞬间 `t=0` 时旧文 alpha 为实际值、新文 alpha 为 0（`text_elapsed < 0.08`）；`t = 0.08` 时旧文系数 `1 - SmoothStep(1) = 0`，新文 `SmoothStep(0) = 0` 起步；其后旧文恒 0。故任意时刻旧新文案不会同时为正。

### 5.3 徽记联动（复现胶囊按压效果）

按用户确认的最终效果：复制或截图到达后，徽记完整复现一次当前胶囊的真实按压效果（不再使用旧的 Copy / Screenshot / Repeat 能量包络振翅）：

1. 按下瞬间叠加点击脉冲 `Pulse(now, kLogoClickPulse)`（0.95，与胶囊 `BeginPress` 同源）；
2. 保持 Pressed 形态 `kLogoPressHoldSeconds = 0.12s`（翅膀收拢下沉，`stance` 目标 -0.6）；
3. 到达保持时长后释放，按当前 Hover / Idle / Media 立场从当前姿态与速度连续回弹。

- `LogoMotion::Press(now)` 只登记复现的保持截止时刻并触发同一个 `Pulse`；`Step` 在保持期内把按压复现并入 `pressed` 输入；保持期即使姿态已收敛也返回忙碌，确保帧循环持续到按时释放。
- 释放沿用既有 `BeginSegment` 速度接续；从 Pressed 释放回 Hover / Media 不追加进入脉冲，与真实松手一致。
- 单测以 60fps 对照自动复现与手动按下（`Pulse(kLogoClickPulse)` + 0.12s `pressed=true` 后释放）逐帧能量一致；并断言展翅峰值 >0.37、收翅下沉 < -0.2、悬停 / 媒体立场叠加连续不越界、`Reset` 清除未完成复现、既有 `Pulse` 回归。
- 删除旧的 Copy / Screenshot / Repeat 绝对能量包络与槽位管理；`SignalGestureFor` 仅保留主文 / 辅文揭示窗口与落定时长。
- 触发点：新入场进入 Entering 时（Waking 在进入 Entering 时，不在下滑途中）；换字 / 退场再入触发新按压；自身复制成功触发按压；同文案复拍（距上次 ≥0.30s）再次按压；失败与减少动效不触发。

### 5.4 状态与形态优先级矩阵

| 序号 | 当前事实（自上而下首个命中） | 行为 |
| --- | --- | --- |
| 1 | `!visible_`（托盘关闭）或 `quitting_`（退出流程已开始）或 `immersive_suppressed_`（未来沉浸抑制）或 `presence()` 为 Hidden / Leaving | **Drop** |
| 2 | 拖出模态循环中（`drag_out_active_`） | **Defer**（单槽待呈现，最新覆盖） |
| 3 | `state_ == Expanded` | `drop_active_` → **DropInDrop**；`failure_toast_active` → **HeaderGestureOnly**；否则 **HeaderToast**（`ShowToast(title, true)` + 手势） |
| 4 | 提示退场中（`phase == Exiting`） | **ResumeFromExit**：从当前退场帧反向接续新入场（含同文案），不等待、不缩宽 |
| 5 | `state_ == Peek` 或 `morphing_` 或 `entrance_active_` 或 `presence() == Appearing` | **Defer**（待稳定 Compact / 形变结束 / 入场完成且 Shown 时结算，超时丢弃）；进入 Expanded 时清空待呈现 |
| 6 | 提示进行中（Waking / Entering / Holding） | 文案相同 → **MergeExtend**（`light_pulse = 距上次手势 ≥ 0.30s`；Waking 仅保持待入场内容）；文案不同 → **MergeSwap**（Waking 仅替换待入场内容与手势；Entering / Holding 换字重演） |
| 7 | 稳定 Compact 且自动隐藏（`dock_hidden_target_ > 0.5f || dock_hidden_ > 0.5f`） | **Wake** |
| 8 | 稳定 Compact 且完整可见 | **Start** |

说明：用户接管只丢弃当前提示（经快照淡出），不清理待呈现槽中随后到达的新信号；进入 Expanded 清空待呈现槽；待呈现槽仅用于层 2/5，`Exiting` 不再走 Defer。

### 5.5 自动隐藏唤醒与回隐

**唤醒（Waking）**：

1. 进入 Waking 前隔离悬停触发：`StopHoverAudit()`、`KillTimer(kHoverEnterTimer)`、`hover_enter_armed_ = false`、`hover_intent_valid_ = false`；不调用 `RevealFromTop`；`woke_for_signal_ = true`、`signal_interacted_ = false`。
2. `RaiseAboveAll()`；`SetDockHidden(0.0f, kSignalWakeDockSeconds, /*force_restart=*/true)`：**即使目标已为 0 也从当前 `dock_hidden_` 强制重设 `dock_anim_from_ / dock_anim_started_ / dock_anim_duration_ = 0.30s`**（解决 `island_window.cpp:415-417` 同目标早退）；强制重启只改位移缓动字段、**不修改 `idle_from_` / `idle` 计时**，由 Waking 调用方显式 `idle_from_ = now`；`StartFrames(); Refresh();`。
3. 首帧即开始下滑（可见反馈 ≤ 1 帧）；驻留内容随壳体参与绘制。
4. `OnFrame` 更新 `dock_hidden_` 后检查：`≤ 0.25`（约 0.202s，位移 11.5dip，品牌顶部余量 1.5dip）→ 切入 Entering：触发手势；主文 0.202+0.08=0.282s 开始显形、0.422s 完全可读。
5. 下滑途中用户真实移动鼠标进入：`OnMouseMove` 置 `cursor_inside_` 并把 `signal_interacted_ = true`；悬停意图接管，进入 Peek 时提示经快照淡出。光标静停顶部中央时因巡检已停、意图计时未布防，不误触速览。

**回隐**：

- 退场完成（FinishSignal）：若 `woke_for_signal_ && !signal_interacted_ && !cursor_inside_ && state_ == Compact && 非媒体播放期` → 立即 `SetDockHidden(1.0f)`（既有 0.46s 收起），回隐途中再来信号按 Waking 反向接续；否则 `idle_from_ = now`，交由既有 `TickIdleWatch`（5s；媒体播放期常驻不收起，见 `island-media-resident-design.md`）正常收起。
- 快速回隐裁决纯函数 `ShouldQuickRetract(woke, interacted, cursor_inside, state_is_compact, media_resident)` 单测全组合。

### 5.6 交互接管（无硬切、无坐标漂移、形变链不叠加）

**核心机制**：取消提示时冻结当前信号帧为 `SignalSnapshot`（包含 `layout_width`＝取消瞬间 `metrics_from_.width`、`resident_alpha`、`prev_title_alpha / prev_detail_alpha`、`prev_title_shift / prev_detail_shift`、`title_alpha / detail_alpha`、`title_shift / detail_shift`、旧/新文案）。离开信号态后的第一次形变把此刻屏幕画面整体作为 outgoing 淡出；**该次交接形变收敛之前到达的任何新的 `SetState` 一律排队，不在形变链中途叠加第二次形变**，从而不存在链式回亮、中间态跳变或累计透明度问题。

**分派（不以 `state_ == Compact` 作为形变期前提，不依赖 `from_state_`）**：

```text
if (signal_phase_ != Idle && state_ == Compact && !morphing_)
    → DrawSignal（当前提示）

else if (morph_from_signal_ && morphing_)            // 仅首段交接形变
    ├─ A. IsPeekLadder()（信号 → Peek）
    │      DrawPeekMorph(t = PeekFormProgress(metrics_.width, snapshot.layout_width, peekW),
    │                   content_alpha = SignalHandoffResidentAlpha(handoff_elapsed, snapshot.resident_alpha),
    │                   brand_alpha = 1, draw_brand = true,
    │                   base_width = snapshot.layout_width,
    │                   layout_width = metrics_.width,        // 实时宽度参与形变
    │                   freeze_marquee = true, frozen_clock)
    │      + DrawSignalTextOverlay(snapshot, alpha = SignalHandoffOverlayAlpha(handoff_elapsed))
    └─ B. 非阶梯（信号 → Expanded）
           DrawSignalSnapshot(snapshot, alpha = ContentOutAlpha(morph_t), include_brand = true)
           + if ContentInAlpha(morph_t) > 0.004: DrawState(Expanded, ContentInAlpha, true)

else 既有分派
```

**状态跳转排队（消除链式合成）**：

- `SetState(next)` 入口：若 `morph_from_signal_ && morphing_ && next != state_`：不改变任何状态，记录 `pending_state_after_handoff_ = next`（最新覆盖）并返回。典型来源：Peek 交接中点按（`OnLeftButtonDown` 的 Peek→Expanded）、Expanded 形变中点壳层留白（`Dismiss` → `SetState(Compact)`）。
- `SetState` 入口条件必须带 `AnimationsEnabled()`：`if (AnimationsEnabled() && morph_from_signal_ && morphing_ && next != state_)` 才排队；减少动效下立即清空 `morph_from_signal_` / 快照 / 排队并走既有瞬时切换。排队分支仍**无条件**执行 `if (next == Expanded) pending_slot_.Clear()` 并复位 `signal_has_pending_`，保证排队进入 Expanded 时期间 Defer 的待呈现被清掉。
- `OnFrame` 中形变收敛（`unit >= 1`）时：先完成既有形变收尾（`morphing_ = false`、`Refresh`），再清 `morph_from_signal_` / `SignalSnapshot` / 轮播冻结并补偿（见下），若 `pending_state_after_handoff_` 有值则取出并调用正常 `SetState(pending)`（走既有稳定态形变，例如 Peek→Expanded 或 Dismiss→Compact，不再带信号快照）；**执行后必须令本帧 `busy = true`（或把 `morphing_` 并入返回条件 `busy || morphing_`）**，因为此时 `frames_running_` 仍为真、`StartFrames()` 为空操作，若本帧无其他动画又返回 false，`AdvanceFrame` 会立刻 `StopFrames()`，新形变将停在 `morph_t = 0` 且无定时器唤醒。该不变量写入 S14 并在编码时静态核验。
- 效果：交接形变最多持续 0.32s，期间点击意图被保留且在当前形变落稳后立即执行，不丢点击、不回闪、不叠加形变、不需要 `OutgoingComposite` / 累计 alpha。
- 减少动效：`morph_from_signal_` 不置位，`SetState` 走既有瞬时切换并清空 `pending_state_after_handoff_` / 快照。

**A 路径时间线与常驻内容连续**：

- `handoff_elapsed = now - signal_handoff_started_`；
- 文字 overlay：`SignalHandoffOverlayAlpha(elapsed) = 1 - SmoothStepUnit(clamp(elapsed / 0.12))`，0–0.12s 淡出归零；
- 常驻内容：`SignalHandoffResidentAlpha(elapsed, start) = max(start, SmoothStepUnit(clamp((elapsed - 0.12) / 0.16)))`：若 `start > 0`（取消瞬间常驻可见，如入场前 0.08s 内、退场 0.108s 后、Waking 未揭示阶段）从该实际透明度起步并升至 1，不闪没；若 `start == 0`（Holding / 退场前段）0.12s 内为 0、0.12–0.28s 渐入至 1。
- 零重叠：入场 / 退场保证 `resident_alpha` 与文案 alpha 不同时为正；`start > 0` 时快照文字 alpha 为 0，仅常驻在屏；`start == 0` 时 overlay 0–0.12s 退净后常驻才渐入。

**A 路径坐标连续（base_width 与 layout_width 分工）**：

- `DrawPeekMorph` 新增两个宽度参数：`base_width`（仅紧凑端起点：无媒体 `brand_x` 起点 `pad + 12 + (peekW - base_width)/2`、三点刻度 `dots_x = pad + base_width - 16 + (peekW - base_width)/2`）与 `layout_width`（默认 `metrics_.width`，用于 `x_offset = (layout_width - peek.width) * 0.5`、媒体 `text_right = min(pad + peekW - 58, pad + layout_width - 28)` 及所有宽度相关布局）。默认值下与原实现逐像素等价。
- 取消瞬间 `snapshot.layout_width = metrics_from_.width`（通常 176，稳定态 156）。A 路径 `base_width = snapshot.layout_width`、`layout_width = metrics_.width`（活形变：`PeekFormProgress(current, base, peek)` 首帧 t=0）；首帧 W = base 时品牌可视 x 由 `PeekCompactBrandVisualX(media, pad, base, peek)` 给出：
  - 有媒体：`x_offset = 0`，`brand_x = pad + 14` → 可视 `pad + 14`（与 base / peek 无关）；
  - 无媒体：`(base - peek)/2 + [pad + 12 + (peek - base)/2]` = `pad + 12`。
  - 即纯函数 **`PeekCompactBrandVisualX(media, pad, base, peek) = media ? pad + 14 : (base - peek)/2 + pad + 12 + (peek - base)/2`**（无媒体恒等于 `pad + 12`，有媒体恒等于 `pad + 14`），与信号帧锚点重合，单测断言 B=156 / B=176。
- `DrawSignal` 的常驻层使用 `base_width = metrics_.width`、`layout_width = metrics_.width`，在 156→176 任意宽度下与取消瞬间同源。

**B 路径（信号 → Expanded）与冻结 layout_width**：

- `SignalSnapshot` 冻结 `layout_width = metrics_from_.width`；`DrawSignalSnapshot(snapshot, alpha, include_brand)` 绘制：
  - 常驻层：`snapshot.resident_alpha > 0.004` 时 `DrawPeekMorph(painter, 0, 0, content_alpha = snapshot.resident_alpha * alpha, draw_brand = false, base_width = snapshot.layout_width, layout_width = snapshot.layout_width, freeze_marquee = true, frozen_clock)`；
  - 徽记：`include_brand` 为真时按 `alpha` 绘制（`brand_alpha = alpha`）；
  - 旧 / 新文案：各 alpha 与位移均乘以 `alpha`。
- outgoing 以 `alpha = ContentOutAlpha(morph_t)`（morph_t 0–0.34 内）淡出，**冻结 `layout_width` 不随实时窗口变宽而横移**，全程画面保持在取消瞬间位置；incoming `DrawState(Expanded, ContentInAlpha(morph_t), true)`（0.40–0.96）淡入，零重叠。首帧 `morph_t=0` 时 `ContentOutAlpha=1`，与取消瞬间屏幕逐项相等（含常驻层、徽记、旧/新文案）。
- 不使用 `DrawState(Peek)` 的 `t=1`，不重算快照 alpha 到 1，不存在链式第二次形变。

**轮播冻结跨交接**：

- 轮播冻结从进入 Entering 开始，**持续到交接形变收敛**（`morph_from_signal_` 清除时）或硬清；`CancelActiveSignal` **不提前补偿 / 不解除冻结**。交接形变收敛时统一 `marquee_started_ += now - marquee_freeze_started_`、清冻结并恢复；A 路径 / B 路径 / 快照绘制均传 `freeze_marquee = true, frozen_clock = marquee_freeze_started_`（与 6.5 一致）。

**改写顺序与签名**：

- `SetState(Peek / Expanded)` 先 `CancelActiveSignal(next == Expanded)`（签名 `void CancelActiveSignal(bool clear_pending)`；不触碰 `metrics_`；冻结 `SignalSnapshot`、`morph_from_signal_ = true`、`signal_handoff_started_ = now`、清阶段与截止、保留轮播冻结；`clear_pending` 清空待呈现槽）→ 再取 `metrics_from_ = metrics_` → 设置 `peek_morph_base_w_`（Peek 目标取当前 `metrics_.width`；否则复位 156）。

**命中区同步**：

- `IslandHitInput` 增加可选覆盖字段 `surface_width / surface_height / surface_radius`（0 表示该字段沿用 `MetricsFor(state)`，逐字段回退）。
- `ResolveHit` 在 `state_ == Compact` 时传入当前 `metrics_`；`HitTestIsland` 圆角判定使用覆盖后的表面；绘制、命中、窗口级 `HitTest` 同源，消除 176dip 两侧各 10dip 死区。

### 5.7 主题、DPI、减少动效与媒体并存

| 维度 | 规则 |
| --- | --- |
| 主题令牌 | 始终 `SurfaceRole::IslandCapsule`；宽度变化不触发额外环境光采样；主题切换立即重绘 |
| DPI / 显示变化 | 全 DIP 表达；`WM_DISPLAYCHANGE` 刷新剪贴板显示器快照，提示不中断 |
| 减少动效 | 禁止自动隐藏；入场 / 退场瞬时；`hold_until_ = now + 1.50`；`kFeedbackTimer` 回调同步收尾；不调度手势 |
| 媒体轮播 | 进入 Entering 时记录冻结时刻并传 `freeze_marquee=true / frozen_clock`；停留期不推进不重绘；**冻结贯穿接管交接**，在 `FinishSignal` 或交接形变收敛时统一将暂停时长补入 `marquee_started_` 并恢复；`Draw()` 顶部置 `marquee_overflow_ = false` 防 90fps |
| 媒体时间线 | `SignalCoversResidentContent()` 为真时 `UpdateTimelineTimer` 不布防、`OnTimer(kTimelineTimer)` 不重绘；Entering 进入 / 取消 / 收尾后主动 `UpdateTimelineTimer()` |
| 无媒体空闲 | 覆盖徽记 + 右侧刻度；退场恢复原位，锚点不跳 |
| 系统级操作 | 保持 `WS_EX_NOACTIVATE`，不抢焦点、不阻断快捷键 |

---

## 6. 运行架构与状态机

### 6.1 模块与数据流

```text
剪贴板更新 WM_CLIPBOARDUPDATE（UI 线程）
  └─ ClipboardHistory::Capture：闸门 + SelectClipboardSlot 选定唯一槽位
        ├─ Files / Text：校验成功即入队 notices_ + Post(kClipboardChanged)
        ├─ Image：UI 线程一次候选判定
        │     ├─ 非候选：入队 {Image}（后台成败不再补发）
        │     └─ 候选：入队由截图库接管；仅当队满 / 保存解码失败 / 无观察者 / 观察者 false 时
        │               经 fallback_notices + Post(kClipboardChanged) 回退 {Image}
        └─ 既有后台任务 → kClipboardChanged（列表刷新）

截图库工作线程
  └─ ScreenshotStore：登记 PendingSignal{notice, generation, live}（impl_->mutex）→ Post kScreenshotsChanged

UI 线程消息分发（App::HandleHostMessage，零新增消息号）
  ├─ kClipboardChanged：ApplyPendingResults（排水 fallback，代际过滤）→ IslandWindow::OnClipboardChanged
  │     └─ clipboard_.TakeCaptureNotices() → OnCaptureNotices
  ├─ kScreenshotsChanged：ApplyPendingResults（排水、代际 / live 过滤、哈希去重）→ IslandWindow::OnScreenshotsChanged
  │     └─ screenshots_.TakeCaptureNotices() → OnCaptureNotices
  └─ WM_DISPLAYCHANGE：clipboard_.RefreshMonitorSizes()

IslandWindow（island_window_signal.cpp）
  ├─ island_signal.h（头文件内联纯逻辑）
  ├─ logo_motion（绝对能量包络 + 既有立场 / 脉冲）
  └─ island_window_draw（DrawSignal / DrawSignalSnapshot / 接管交叉淡化）
```

依赖方向：`island_window_*` → `island_signal.h` / `capture_notice.h` / `logo_motion` / `island_layout`；平台层只依赖 `capture_notice.h` 与 `screenshot_index` 纯规则，不包含界面头文件；`island_signal.h` 不依赖窗口、定时器、平台句柄。

### 6.2 信号生命周期状态机

`SignalPhase`：`Idle / Waking / Entering / Holding / Exiting`。

```text
                     ┌── 同文案：延长 + 复拍 / 异文案：换字重演 ──┐
                     ▼                                            │
Idle ─隐藏态─▶ Waking ─≤0.25─▶ Entering ─settled─▶ Holding ─hold 到─▶ Exiting ─0.24s─▶ Idle
 │               │                ▲                     │               │                 │
 └─可见态─────────────────────────┘                     │               └─ 新信号 → ResumeFromExit（从退场帧反向接续）
                                                         └─ 用户接管 → 冻结快照；形变收敛后清快照
```

**执行纪律**：

1. **进入 Entering（正常 / 换字 / 退场再入）**：记录 `enter_started_`（正常与反转起点）、`width_from_t` / `resident_from_alpha`、`text_started_`、`prev_title_alpha / prev_detail_alpha / prev_title_shift / prev_detail_shift`（正常为 0；换字取当前帧实际 alpha 与位移；反转取退场帧对应值）；`phase = Entering`；触发手势；`StartFrames(); Refresh();`；`ArmFeedbackTimer()`。
2. **Entering 完成**：条件 `SignalActiveSettled(now - enter_started_, now - text_started_, kind)`（等价于进入起点后 `SignalEnterTotalSeconds(text_start_offset, kind)`）；完成时显式把宽度吸附到 1、常驻 0、文案 1、位移 0 并 `ApplyGeometry()`；`phase = Holding`；`hold_until_ = enter_started_ + SignalEnterTotalSeconds(...) + 1.50`；`ArmFeedbackTimer()`。**不存在固定 0.34s 切 Holding 的硬编码**；截图 `settle = 0.44s`。
3. **Holding → Exiting**：`kFeedbackTimer` 到 `hold_until_` 或 `OnFrame` 兜底 → `BeginExit(now)`：`exit_started_ = now`、`exit_start_ = 稳定帧 {width_t=1, resident=0, prev_*=0, title=1, detail=1, shifts=0}`、`phase = Exiting`；**立即 `StartFrames(); Refresh(); ArmFeedbackTimer();`**。
4. **Exiting 完成**：`OnFrame` 或兜底定时器到达 `exit_started_ + 0.24s` → `FinishSignal(now)`（仅 `phase == Exiting` 执行，可重入）：宽度归 0、`metrics_ = MetricsFor(Compact)`、`ApplyGeometry()`、清阶段 / 快照 / 形变排队标志、补偿轮播冻结（`marquee_started_ += now - marquee_freeze_started_`、清冻结）、恢复时间线定时器、`idle_from_ = now`、`UpdateTimelineTimer()`；按 5.5 快速回隐或普通闲置；`StartFrames(); Refresh();` 重启帧循环（恢复轮播再重绘）。
5. **Holding 静置**：徽记 bell 最晚 0.56s 归零后 `OnFrame` 返回 false 停帧；仅 `kFeedbackTimer` 在 `hold_until_` 唤醒；不产生周期重绘。
6. **减少动效**：进入时直接静态终态并 `hold_until_ = now + 1.50`；`kFeedbackTimer` 回调同步 `BeginExit` → `FinishSignal`（0 时长退场，立即 `ApplyGeometry + Refresh`），不依赖帧循环。
7. **MergeExtend**：`hold_until_ = max(hold_until_, now + 1.50)`；`light_pulse` 为真时 `logo_motion_.Repeat(now)`；**`StartFrames(); Refresh(); ArmFeedbackTimer();`**；Waking 阶段不改时间。
8. **MergeSwap（Entering / Holding）**：先按当前阶段采样出实际已渲染帧，捕获其 `title_alpha / detail_alpha / title_shift / detail_shift` 作为 `prev_*`；`text_started_ = now`；更新通知 / 文案 / 手势；`hold_until_ = enter_started_ + SignalEnterTotalSeconds(now - enter_started_, new_kind) + 1.50`；`StartFrames(); Refresh(); ArmFeedbackTimer();`；`enter_elapsed` 不重启。Waking 阶段仅替换待入场通知与手势，不重启下滑。
9. **ResumeFromExit（Exiting 中）**：取 `E = SampleSignalExit(now - exit_started_, exit_start_, animate)`；`width_from_t = E.width_t`、`resident_from_alpha = E.resident_alpha`、`prev_title_alpha = E.title_alpha`、`prev_detail_alpha = E.detail_alpha`、`prev_title_shift = E.title_shift`、`prev_detail_shift = E.detail_shift`；更新通知 / 文案；`enter_started_ = now`、`text_started_ = now`、`phase = Entering`；触发手势；`hold_until = now + SignalSettleSeconds(kind) + 1.50`；`StartFrames(); Refresh(); ArmFeedbackTimer();`。**禁止**把退场再入误接到 `BeginEntering`（width=0）或先 `FinishSignal`。
10. **用户抢占取消与形变期排队**：`SetState` 入口若 `AnimationsEnabled() && morph_from_signal_ && morphing_ && next != state_`，只记录 `pending_state_after_handoff_ = next` 并返回（不改变状态；`next == Expanded` 时仍无条件清待呈现）；否则 `SetState(Peek / Expanded)` 在取 `metrics_from_` 前调用 `CancelActiveSignal(next == Expanded)`（不触碰 `metrics_`；清阶段 / 截止 / 恢复时间线；保留轮播冻结；`clear_pending` **无条件**清空待呈现槽，即使 `phase == Idle`），随后正常取 `metrics_from_` 并设置 `peek_morph_base_w_`。`CancelActiveSignal` 的前置条件：**仅当 `signal_phase_ != Idle || morph_from_signal_` 时**才采样并冻结 `SignalSnapshot`（`layout_width = 当前 metrics_.width`、`resident_alpha`、prev/current 的 alpha 与位移、文案；`Waking` 等驻留内容在屏的帧按当前静止帧采样：`resident_alpha = 1`、文案 alpha = 0；否则按当前阶段采样实际帧），置 `morph_from_signal_ = true`、`signal_handoff_started_ = now`；普通（非信号）Peek / Expanded 切换不进入交接、不排队，保持既有点击即时性。`OnFrame` 中该交接形变收敛时：清除 `morphing_`、`morph_from_signal_`、`SignalSnapshot`，统一补偿轮播冻结（`marquee_started_ += now - marquee_freeze_started_`、清冻结），再取出并执行 `pending_state_after_handoff_`（走稳定态正常 `SetState`），**执行后本帧必须令 `busy = true` 或返回 `busy || morphing_`**（见 5.6）。快照保留至该收敛时刻或新提示 / 硬清。`HideIsland` / `ResetToCompact` 调 `ClearSignal()`（硬清阶段、快照、待呈现、`pending_state_after_handoff_`、`woke_for_signal_`、`signal_interacted_`、轮播冻结并补偿；不触碰 `logo_motion_`）。
11. **拖出收尾**：`island_window_drag_out.cpp` 在 `StartFrames()` 后 `PumpSignal(now)`；拖出期间 `OnTimer` 既有早退使信号定时器静默，`EnqueueSignal` 只写待呈现槽不刷新。
12. **待呈现结算（`PumpSignal`）**：仅在稳定 Compact（`state==Compact && !morphing_ && presence==Shown && !entrance_.active()`）执行；`pending_slot_.Take(now, 1.20s, ...)` 新鲜则按层 7/8 呈现，过期丢弃。进入 Expanded、`ClearSignal` 清空待呈现。
13. **退出闸门**：公开方法 `IslandWindow::SetQuitting()` 由 `App::PlayExitAndWait` 入口（`app.cpp:1025`）调用：置 `quitting_ = true` 并 `ClearSignal()`；`SignalArrivalInput.quitting` 位于第 1 层。

**定时器与帧循环职责**：

| 机制 | 职责 |
| --- | --- |
| `OnFrame` | Waking 阈值检查；Entering / Exiting 连续采样并 `ApplyGeometry`；Holding 到期兜底；形变收敛清除快照标志；`AdvanceSignalFrame(now)` 返回 busy 并入重绘 |
| `kFeedbackTimer`（并入 `ArmFeedbackTimer` / `NextSignalDeadline` / `AdvanceSignalDeadline`） | Entering 截止（`enter_started + SignalEnterTotalSeconds`）、`hold_until_` 到点 `BeginExit`（重启帧循环）、Exiting 截止兜底（`exit_started + 0.24`）调 `FinishSignal`、减少动效同步结算；不新增定时器 |
| 帧循环启动点 | Entering 开始、`BeginExit`、复拍、换字、退场再入、取消 / 收尾恢复、Waking 开始 |
| 帧循环停止条件 | `AdvanceSignalFrame` 无运动、徽记 bell 归零、无其他动画（如形变）；Holding 静置自动停帧 |

### 6.3 纯逻辑契约（`src/ui/island/island_signal.h`，头文件内联）

无 `.cpp`：测试目标直接包含即可单测；灵动岛目录 17 → 19 文件（<20，单领域）。不含窗口、定时器、平台句柄。

```cpp
namespace gw {

enum class SignalPhase { Idle, Waking, Entering, Holding, Exiting };
enum class SignalPresence { Hidden, Appearing, Shown, Leaving };

struct SignalText { std::wstring title; std::wstring detail; };
inline SignalText FormatSignal(const CaptureNotice& notice);

struct SignalGestureSpec {
    float title_start, title_end;
    float detail_start, detail_end;
    float resident_out;
    inline float settle() const; // max(0.34f, title_end, detail_end)
};
inline SignalGestureSpec SignalGestureFor(CaptureKind kind);

inline constexpr float kSignalEnterGeometrySeconds = 0.34f;
inline constexpr float kSignalHoldSeconds = 1.50f;
inline constexpr float kSignalExitSeconds = 0.24f;
inline constexpr float kSignalSwapOutSeconds = 0.08f;
inline constexpr float kSignalRepeatGapSeconds = 0.30f;
inline constexpr float kSignalPendingMaxSeconds = 1.20f;
inline constexpr float kSignalHandoffOutSeconds = 0.12f;
inline constexpr float kSignalHandoffResidentDelay = 0.12f;
inline constexpr float kSignalHandoffResidentDuration = 0.16f;

// 采样：见 5.2 的 SignalFrame / SignalActiveInput / SampleSignalActive / SampleSignalExit
inline SignalFrame SampleSignalActive(const SignalActiveInput& in);
inline SignalFrame SampleSignalExit(float elapsed, const SignalFrame& start, bool animate);
inline float SignalSettleSeconds(CaptureKind kind);
inline bool SignalActiveSettled(float enter_elapsed, float text_elapsed, CaptureKind kind);
inline float SignalEnterTotalSeconds(float text_start_offset, CaptureKind kind);
inline float SignalHandoffOverlayAlpha(float elapsed);
inline float SignalHandoffResidentAlpha(float elapsed, float start_resident_alpha);
inline float PeekFormProgress(float current_width, float base_width, float peek_width);
inline float PeekCompactBrandVisualX(bool media, float window_pad, float base_width,
                                    float peek_width);
inline float CompensateMarqueeStart(double started, double paused_seconds);

struct SignalArrivalInput {
    bool visible{false};
    SignalPresence presence{SignalPresence::Hidden};
    bool quitting{false};
    bool immersive_suppressed{false};
    IslandState state{IslandState::Compact};
    bool morphing{false};
    bool entrance_active{false};
    bool drag_out_active{false};
    bool drop_active{false};
    bool hidden_dock{false};
    SignalPhase phase{SignalPhase::Idle};
    bool same_text{false};
    float seconds_since_gesture{0.0f};
    bool failure_toast_active{false};
};
enum class SignalAction {
    Drop, Defer, DropInDrop, HeaderGestureOnly, HeaderToast,
    ResumeFromExit, MergeExtend, MergeSwap, Wake, Start,
};
struct SignalArrival {
    SignalAction action{SignalAction::Drop};
    bool light_pulse{false};
};
inline SignalArrival DecideSignalArrival(const SignalArrivalInput& input);

struct SignalPendingSlot {
    bool has{false};
    CaptureNotice notice{};
    double received{0.0};
    inline void Offer(const CaptureNotice& value, double now);
    inline bool Take(double now, float max_age_seconds, CaptureNotice* out); // 过期也清空
    inline void Clear();
};
inline bool PendingSignalFresh(double now, double received, float max_age_seconds);
inline bool ShouldQuickRetract(bool woke_for_signal, bool interacted, bool cursor_inside,
                               bool state_is_compact);

}  // namespace gw
```

**`DecideSignalArrival` 判定顺序**：① `!visible || quitting || immersive_suppressed || presence==Hidden || presence==Leaving` → Drop；② `drag_out_active` → Defer；③ `state==Expanded` → DropInDrop / HeaderGestureOnly / HeaderToast；④ `phase==Exiting` → ResumeFromExit；⑤ `state==Peek || morphing || entrance_active || presence==Appearing` → Defer；⑥ `phase != Idle` → `same_text ? MergeExtend(light_pulse = seconds_since_gesture ≥ 0.30) : MergeSwap`；⑦ `hidden_dock` → Wake；⑧ Start。

### 6.4 窗口编排（`src/ui/island/island_window_signal.cpp`，新增）

新增私有成员 / 方法（声明于 `island_window.h` 私有段；公开面仅新增 `SetQuitting()`）：

| 成员 / 方法 | 职责 |
| --- | --- |
| `OnCaptureNotices(std::vector<CaptureNotice>)` | 逐条 `FormatSignal` 并 `EnqueueSignal` |
| `EnqueueSignal(const CaptureNotice&, double now)` | 组装 `SignalArrivalInput` → `DecideSignalArrival` → 执行动作（Drop / Defer / DropInDrop / HeaderGestureOnly / HeaderToast / ResumeFromExit / MergeExtend / MergeSwap / Wake / Start） |
| `PumpSignal(double now)` | 稳定 Compact 下结算待呈现槽 |
| `BeginEntering(const CaptureNotice&, double now)` | 正常入场：宽度从 0、常驻从 1、揭示起点 now、手势、帧循环、截止 |
| `ResumeFromExit(const CaptureNotice&, double now)` | 从当前退场帧接续（见 6.2#9） |
| `BeginExit(double now)` | 退场起点帧、重启帧循环、重布截止 |
| `FinishSignal(double now)` | 可重入收尾：归位、清状态 / 快照、恢复轮播 / 时间线、回隐裁决、重启帧循环 |
| `AdvanceSignalFrame(double now)` | OnFrame 推进：Waking 阈值、Entering / Exiting 采样与几何、Holding 兜底；返回 busy |
| `AdvanceSignalDeadline(double now)` | kFeedbackTimer 回调：Entering / Hold / Exiting 到点结算（含减少动效同步收尾） |
| `CancelActiveSignal(bool clear_pending)` | 仅 `signal_phase_ != Idle || morph_from_signal_` 时按 5.6 冻结 `SignalSnapshot`（含 `layout_width`，仅动效开启并置 `morph_from_signal_`）、清阶段 / 截止、恢复时间线、**保留轮播冻结**；`clear_pending` 无条件清待呈现；不清 `metrics_`；形变收敛后由 OnFrame 清 `morph_from_signal_` / 快照并统一补偿轮播 |
| `ClearSignal()` | 硬重置（HideIsland / ResetToCompact / SetQuitting） |
| `NextSignalDeadline() const` | Entering / Holding / Exiting 最近截止，供 `ArmFeedbackTimer` |
| `SignalCoversResidentContent() const` | 轮播冻结与媒体时间线门控 |
| 状态成员 | 阶段、通知、当前 / 前文案、`enter_started_`、`enter_elapsed` 基、`text_started_`、`prev_*_alpha / prev_*_shift`、`hold_until_`、`exit_started_`、`exit_start_`、`SignalPendingSlot`、`woke_for_signal_`、`signal_interacted_`、`quitting_`、`morph_from_signal_`、`signal_handoff_started_`、`SignalSnapshot`（含 `layout_width`、`resident_alpha` 与全部 alpha / 位移）、`pending_state_after_handoff_`、`peek_morph_base_w_`、轮播冻结标志 / 时刻等 |

**现有文件接入点**：

| 文件 | 接入 |
| --- | --- |
| `island_window_data.cpp` `OnClipboardChanged` | 末尾 `OnCaptureNotices(clipboard_.TakeCaptureNotices())` |
| `island_window_data.cpp` `OnScreenshotsChanged` | 复制结果处理后 `OnCaptureNotices(screenshots_.TakeCaptureNotices())` |
| `island_window_actions.cpp` 复制成功分支 | `logo_motion_.Press(now); StartFrames();`，失败逻辑不变 |
| `island_window.cpp` `SetState` | 入口：若 `AnimationsEnabled() && morph_from_signal_ && morphing_ && next != state_` → 记录 `pending_state_after_handoff_ = next`（`Expanded` 同时无条件清待呈现）并返回；否则先 `CancelActiveSignal(next == Expanded)`（仅 `signal_phase_ != Idle || morph_from_signal_` 时冻结快照并置交接）再取 `metrics_from_`；目标 Peek 记录 `peek_morph_base_w_ = metrics_from_.width`，其余目标复位 156；末尾稳定 Compact 时 `PumpSignal(now)`；减少动效分支清 `morph_from_signal_` / 快照 / 排队 |
| `island_window.cpp` `OnFrame` | 形变 / 入场完成时 `PumpSignal(now)`；形变收敛时清 `morph_from_signal_` / 快照、统一补偿轮播、执行 `pending_state_after_handoff_`；调用 `AdvanceSignalFrame(now)` 并入 `busy` |
| `island_window.cpp` `HideIsland` / `ResetToCompact` | `ClearSignal()` |
| `island_window.cpp` `CanAutoHide` | 追加 `signal_phase_ == SignalPhase::Idle && !signal_has_pending_` |
| `island_window.cpp` `ArmFeedbackTimer` / `OnTimer(kFeedbackTimer)` | 纳入 `NextSignalDeadline()`；回调内在既有反馈处理后调用 `AdvanceSignalDeadline(now)` 再统一重布防 |
| `island_window.cpp` `UpdateTimelineTimer` / `OnTimer(kTimelineTimer)` | `SignalCoversResidentContent()` 时不布防、不 `Refresh()` |
| `island_window.cpp` `SetDockHidden` | 增加可选时长与 `force_restart` 参数：Waking 传 `(0, 0.30, true)` 从当前进度强制重启；既有调用默认行为不变 |
| `island_window.cpp` `PeekFormT` | 改用 `PeekFormProgress(metrics_.width, peek_morph_base_w_, peek.width)` |
| `island_window_input.cpp` `OnMouseMove` | 进入胶囊且信号阶段非 Idle 时置 `signal_interacted_ = true`（约 +3 行） |
| `island_window_drag_out.cpp` 收尾 | `StartFrames()` 后 `PumpSignal(now)` |
| `island_window_draw.cpp` | 分派见 5.6 / 6.5；`DrawSignal`、`DrawSignalTextOverlay`、`DrawSignalSnapshot`、`DrawPeekMorph` 新增参数（`content_alpha / brand_alpha / draw_brand / base_width / layout_width / freeze_marquee / frozen_clock`，默认值保持现状） |
| `island_layout.h/.cpp` | `IslandHitInput` 表面覆盖字段与逐字段回退 |
| `logo_motion.h/.cpp` | 包络 bell 槽与 `Gesture / Repeat / Step / Reset` 扩展；`Pulse` 语义不变 |
| `theme.h` | `metric::kIslandSignalW = 176.0f` |
| `screenshot_index.h/.cpp` | `MonitorSize`、`EnumerateMonitorSizes`、`MonitorSizesMatch`、`ScreenshotSignalHistory`、`ShouldAcceptScreenshotNotice`、`IsFreshScreenshotWrite`、`FileLastWriteUnixMs` |
| `clipboard_history.h/.cpp` | `TakeCaptureNotices`、`RefreshMonitorSizes`（`Start` 首次初始化）、通知入队、`ClipImageObserver` 返回 bool、候选透传、fallback 通知（失败必 Post）、`Clear` 无条件代际 |
| `screenshot_store.h/.cpp` | `TakeCaptureNotices`、观察者 bool 与信任候选、先登记通知再固定、`PendingSignal`、`AdoptFolderScreenshot(live, event_ms, generation)`、`Generation`、提交时捕获代际、`Clear` 同锁代际++与清历史 |
| `app.cpp` | `PlayExitAndWait` 调 `SetQuitting()`；`WM_DISPLAYCHANGE` 调 `RefreshMonitorSizes()`；观察者 lambda 返回 bool（约 +6 行） |
| `island_window.h` | 私有声明；公开新增 `SetQuitting()` |

**未来沉浸抑制接入契约**：`SetImmersiveSuppressed(true)` 内部 `ClearSignal()` 并置位 `immersive_suppressed_`，该位进入 `SignalArrivalInput` 第 1 层；定时器 / 绘制 / 轮询的静默由沉浸抑制方案自身的全链路机制承担。与截图工具协同：截图工具进程（`IsScreenshotProducerName` 及 UWP 壳子窗口归属）不参与沉浸全屏判定；若仍因瞬时遮挡进入抑制，抑制期间到达的截图通知单独暂存，抑制在 2s 内退出并恢复展示时补呈现，超过 2s 视为真实全屏场景内截图并丢弃。

**线程纪律**：信号状态读写全部在 UI 线程；工作线程只写受各自互斥保护的队列；不在工作线程触碰窗口；OLE 拖出模态循环中 `EnqueueSignal` 只写待呈现槽、不刷新。

### 6.5 绘制接入（`island_window_draw.cpp`）

- **不透明度安全**：信号 / 快照仅在 `entrance_.content >= 0.999` 时绘制（仲裁已保证入场期不呈现，此处显式防御）；一切交叉淡化使用逐元素颜色透明度与位移，不调用 `PushOpacity`。
- **`DrawSignal`**：
  1. 由阶段与时间组装 `SignalFrame`（Entering / Holding → `SampleSignalActive`；Exiting → `SampleSignalExit`）；
  2. 常驻层：`resident_alpha > 0.004` 时 `DrawPeekMorph(painter, 0, 0, resident_alpha, draw_brand=false, brand_alpha=1, base_width=metrics_.width, layout_width=metrics_.width, freeze_marquee=true, frozen_clock)`（紧凑端左锚定，宽度 156→176 任意时刻均与接管瞬间同源）；
  3. 徽记：在 `MediaPresent() ? pad+14 : pad+12` 绘制一次 `DrawLogo(..., logo_motion_.energy())`；
  4. 旧文案：`prev_title / prev_detail` 按 `prev_title_alpha` / `prev_detail_alpha` 与 `prev_title_shift` / `prev_detail_shift` 绘制；
  5. 新文案：主文 `BodyStrong` 成功色（`title_alpha`、`title_shift`）；辅文 `Micro` 三级色（`detail_alpha`、`detail_shift`、右对齐、`ellipsis=true`）；位移经矩形偏移施加并恢复。
- **`DrawSignalTextOverlay(snapshot, alpha)`**：只绘制快照的旧/新文案（不含徽记、不含常驻层），用于 A 路径叠在 `DrawPeekMorph` 之上；alpha 为 `SignalHandoffOverlayAlpha`。
- **`DrawSignalSnapshot(snapshot, alpha, include_brand)`**：按冻结 `layout_width` 绘制完整静止信号帧：常驻层（`snapshot.resident_alpha > 0.004` 时 `DrawPeekMorph(painter, 0, 0, content_alpha = snapshot.resident_alpha * alpha, draw_brand=false, base_width=snapshot.layout_width, layout_width=snapshot.layout_width, freeze_marquee=true, frozen_clock)`）+ 徽记（`include_brand` 为真时按 `brand_alpha = alpha` 绘制实时 `logo_motion_.energy()`）+ 旧/新文案（alpha 均乘以 `alpha`）；用于 B 路径 outgoing（`include_brand=true, alpha=ContentOutAlpha(morph_t)`），冻结宽度不随实时窗口横移。
- **`DrawPeekMorph` 扩展**：新增可选参数 `content_alpha = 1.0f`（除徽记外全部内容）、`brand_alpha = 1.0f`（徽记不透明度，出向合成传 `alpha` 以便徽记同步淡出）、`draw_brand = true`、`base_width = MetricsFor(Compact).width`（仅紧凑端品牌起点与三点刻度）、`layout_width = metrics_.width`（`x_offset`、媒体 `text_right` 及其他宽度布局；默认取实时宽度保持原实现逐像素等价）、`freeze_marquee = false`、`frozen_clock = 0.0`。`t` 由调用方传入 `PeekFormProgress(...)`；`freeze_marquee` 时不更新 `marquee_title_ / marquee_started_ / marquee_overflow_`，滚动相位按 `frozen_clock` 计算。
- **轮播冻结**：进入 Entering 时记录 `signal_marquee_frozen_ = true`、`marquee_freeze_started_ = now`（若此前无冻结）；**冻结贯穿提示与接管交接**，`CancelActiveSignal` 保留冻结；在 `FinishSignal` 或交接形变收敛（清除 `morph_from_signal_`）时统一执行 `marquee_started_ += now - marquee_freeze_started_`、清冻结并恢复；`Draw()` 顶部仍置 `marquee_overflow_ = false`；提示 / 交接期间所有绘制分支传 `freeze_marquee = true, frozen_clock = marquee_freeze_started_`。

---

## 7. 文件改动面与结构体检

### 7.1 结构体检（物理行用实测值；职责按变更理由计）

| 文件 / 目录 | 物理行 | 顶级职责 | 本次改动 | 阈值判定与处置 |
| --- | --- | --- | --- | --- |
| `src/ui/island/island_window.cpp` | 854 | 生命周期 / 三态形变 / 帧循环 | 钩子、`SetDockHidden` 参数、`PeekFormT`、`ArmFeedbackTimer`、`CanAutoHide` 约 +40 行 | ≥800 预警（<1200）：同职责接线 |
| `src/ui/island/island_window.h` | 397 | 窗口契约 | 私有声明约 +65 行，公开 +1 方法 | 正常 |
| `src/ui/island/island_window_draw.cpp` | 554 | 灵动岛绘制 | `DrawSignal`、文本叠层 / 完整快照、`DrawPeekMorph` 参数化约 +210 行 → 约 764 | <800：同一职责（绘制） |
| `src/ui/island/island_window_input.cpp` | 888 | 输入 / 定时器 | `OnMouseMove` 交互标记约 +3 行 | ≥800 预警（<1200）：同职责增量 |
| `src/ui/island/island_window_signal.cpp`（新增） | 0 | 信号窗口编排 | 约 360 行 | 新建独立职责文件，不堆入 854 行主文件 |
| `src/ui/island/island_signal.h`（新增，头文件内联纯逻辑） | 0 | 信号展示规则与时间线 | 约 390 行 | 纯逻辑无窗口依赖；不新增 `.cpp`；目录 17→19（<20，单领域） |
| `src/ui/island/island_window_data.cpp` | 231 | 数据收敛 | 两处拉取通知约 +2 行 | 正常 |
| `src/ui/island/island_window_actions.cpp` | 205 | 动作语义 | 成功复制分支手势约 +4 行 | 正常 |
| `src/ui/island/island_window_drag_out.cpp` | 131 | 拖出会话 | 收尾 `PumpSignal` 约 +1 行 | 正常 |
| `src/ui/island/island_layout.h/.cpp` | 208 / 495 | 布局命中 | `IslandHitInput` 覆盖字段与逐字段回退约 +14 行 | 正常；既有命中测试零改动 |
| `src/ui/core/motion/logo_motion.h/.cpp` | 47 / 183 | 徽记动效 | 包络 bell 槽与手势扩展约 +80 行 | 同一职责；`Pulse` / Dock 零改动 |
| `src/ui/core/theme/theme.h` | 208 | 令牌 | `kIslandSignalW` 约 +2 行 | 正常 |
| `src/platform/capture/capture_notice.h`（新增） | 0 | 纯数据与纯格式选择 | 约 60 行（显式 `inline`） | 声明头，无状态 |
| `src/platform/capture/screenshot_index.h/.cpp` | 48 / 195 | 截图纯规则 | 显示器快照比对、去重历史、新鲜度、未来写入规则约 +100 行 | 已同时编入主程序与测试目标 |
| `src/platform/clipboard/clipboard_history.h/.cpp` | 122 / 1144 | 剪贴板捕获 | 通知队列、fallback（失败必 Post）、候选透传、`Start` 初始化显示器快照、`Clear` 无条件代际、PNG 解析调用；实施时因增量将超 1200，按结构预算拆出图片捕获与共享工具至 `clipboard_image.cpp` / `clipboard_internal.h`，`clipboard_history.cpp` 收敛至约 899 行 | 达标：主文件 <1200，图片捕获与通知单元独立成文件 |
| `src/platform/capture/screenshot_store.h/.cpp` | 115 / 881 | 截图入库 | `PendingSignal`、观察者 bool 与先登记通知、`live/event_ms` 新鲜度、`Clear` 无条件代际、去重排水；迁出 `MatchesAnyMonitor`；净增约 +70 行 → 约 951 | 预警区（<1200）：同一职责（入库即通知）增量 |
| `src/app/app.cpp` | 1715 | 宿主编排 | `SetQuitting`、`RefreshMonitorSizes`、观察者返回 bool，约 +6 行 | 单点接线 |
| `src/tests/tests.cpp` | 1970 | 单测入口 | 声明并调用 `RunSignalTests() {checks, failures}` 并合并总数，约 +6 行 | 新用例另起文件防膨胀 |
| `src/tests/signal_tests.cpp`（新增） | 0 | 信号纯逻辑单测 | 约 400 行，自含断言与计数 | 独立测试文件 |
| `CMakeLists.txt` | 170 | 显式源文件清单 | 主目标 +1（`island_window_signal.cpp`）；测试目标 +1（`signal_tests.cpp`）；头文件无需列出 | 必须同步 |

同层目录：`src/ui/island` 17 → 19 文件（<20，单领域）；`src/platform` +1 头文件；`src/tests` +1 文件。

### 7.2 改动面清单

- 平台事件源：`capture_notice.h`（新）、`clipboard_history.*`、`screenshot_store.*`、`screenshot_index.*`。
- 动效基础：`logo_motion.*`。
- 灵动岛：`island_signal.h`（新）、`island_window_signal.cpp`（新）、`island_window.h`、`island_window.cpp`、`island_window_input.cpp`、`island_window_data.cpp`、`island_window_actions.cpp`、`island_window_drag_out.cpp`、`island_window_draw.cpp`、`island_layout.*`、`theme.h`。
- 宿主与构建：`app.cpp`、`CMakeLists.txt`、`tests.cpp`、`signal_tests.cpp`（新）。
- 文档：本文件。

---

## 8. 失败处理、隐私与可观测性

| 场景 | 处理 | 用户可见结果 |
| --- | --- | --- |
| 剪贴板文本 / 文件后台提交失败 | UI 线程已入队，保留提示；只记既有 Warn | 恰一条正确提示 |
| 候选图片：队列满 / 保存失败 / 解码失败 / 无观察者 / 观察者 false | 队列满：UI 直接入队回退；其余：写 `fallback_notices{generation}` 并 **`PostMessage(kClipboardChanged)`**（失败分支在 return 前执行）；`ApplyPendingResults` 锁内按代际排水入 `notices_` | 恰一条「已复制 图片」，不静默、不重复 |
| 非候选图片后台失败 | 已由 UI 线程发 `{Image}`，不再补发 | 恰一条 |
| 截图库未启动 / 观察者 false | 返回 false → 剪贴板侧回退 `{Image}` | 提示不缺失 |
| 剪贴板截图固定文件失败 | 通知已先登记并返回 true，固定失败记日志 | 提示保留，无重复 |
| 文件夹通道解析迟到 / 重试 | 通知时间基于 watcher 事件；新鲜度按事件时间比对文件写入时间（含 +2s 容差）；固定成功才入队 | 真截图不漏，旧图不误报 |
| 清空历史 / 截图 | 剪贴板 `Clear` 首行无条件代际++、清 fallback 与 `notices_`；截图库在互斥区内代际++并清通知与历史；文件夹事件与剪贴板提交均在提交时快照代际，旧任务在排水时被过滤 | 无幽灵提示、无清空后条目复活 |
| 敏感内容与隐私 | 排除格式不入队；提示与日志不含内容、文件名、路径、图像 | 无新增隐私面 |
| 徽记叠加 | 包络和钳制在既有 `[-0.8, 1.55]` | 无异常形变 |
| 定时器与停帧 | 每个相位截止均并入 `kFeedbackTimer`；进入 / BeginExit / 取消 / 收尾均显式 `StartFrames + Refresh + ArmFeedbackTimer`；`FinishSignal` 幂等 | 不卡 176 宽、不停摆 |
| 退出 / 未来抑制 | `SetQuitting` 立即 `ClearSignal`；未来 `SetImmersiveSuppressed(true)` 同 | 不越权弹出 |

---

## 9. 验证与测试计划

### 9.1 纯逻辑单元测试（`src/tests/signal_tests.cpp`，新增）

`SignalTestSummary RunSignalTests()` 返回 `{checks, failures}`；`tests.cpp` 的 `main` 合并总数与退出码。全部断言可因实现错误失败。

| 用例组 | 覆盖点与断言 |
| --- | --- |
| 文案格式化 | 文本 / 图片 / 文件 0、1、999、1000 统一「已复制」（0 不产生通知）/ 截图统一「已截图」；detail 恒为空；不含预览文本、文件名、数量与分辨率 |
| 槽位与 PNG 头 | `SelectClipboardSlot`：排除 / 自身 → None；文件 > 文本 > DIB / PNG；DIB 不可读回落 PNG；文件路径数为 0 不选 Files；每输入只返回一个槽。`PngSizeFromBytes`：短数据、坏签名、非 IHDR、0 宽、0 高、超 32768 拒绝；正常大端解析 |
| 激活段采样与接缝 | `SampleSignalActive` 正常入场：`width_t(0)=0`、`width_t(0.34)=1` 单调；`resident_alpha` 0.08 归零；主文 / 辅文窗口端点（起点前 0、终点后 1）；`t ≥ 0.08` 常驻恒 0（零重叠）。**接缝**：Text 在 `enter_elapsed=text_elapsed=0.34`、Screenshot 在 `0.44` 时 `SignalActiveSettled=true` 且帧值精确 `{width=1, resident=0, title=1, detail=1, shifts=0}`（与 Hold 稳态零差）；`SignalActiveSettled(0.34, 0.20, CaptureKind::Screenshot)=false`、`(0.43,0.43, CaptureKind::Screenshot)=false`、`(0.44,0.44, CaptureKind::Screenshot)=true`。`InterpolateMetrics(compact, signal, width_t)` 全程高 36 圆角 18（A3）。`SignalSettleSeconds` Copy 0.34 / Screenshot 0.44；`SignalEnterTotalSeconds(offset, kind)` 边界（offset 0 → settle；offset 0.2 + screenshot → 0.64）。 |
| 换字与退场再入连续性 | 换字于旧主文 alpha=0.4 / 0.057、旧辅文 alpha=0.286，旧主文位移 +4 / +2、旧辅文位移 +3 / +1：`text_elapsed=0` 帧 `prev_title_alpha / prev_detail_alpha / prev_title_shift / prev_detail_shift` 精确等于传入值（**位移无瞬跳**）、新 title=0；`text_elapsed=0.08` 时 prev=0 且新 title=0（零重叠）；新文按窗口恢复 1；`enter_elapsed` 连续不受换字影响。退场再入：分别取 `E = SampleSignalExit(0.02 / 0.10 / 0.20, stable)`（覆盖文字非零、文字接近零、常驻非零三种起点，具体含 0.02s 时 title/detail 均非零、0.20s 时 resident 非零），以其构造激活输入：`elapsed=0` 时 `width_t / resident_alpha / prev_title_alpha / prev_detail_alpha / prev_title_shift / prev_detail_shift` 与 E 的 `width_t / resident_alpha / title_alpha / detail_alpha / title_shift / detail_shift` 逐项相等（误差 <1e-5）；0.08 旧字退净且位移平滑过渡到 -3dip；0.34/0.44 后稳定。 |
| 退场采样 | 任意 start（如 width=0.6,title=0.5,detail=0.3,resident=0.4）：elapsed=0 精确等于 start；末帧收敛 `{0,1,0,0}`；稳定退场旧主文在 u=0.42 即 0.1008s 精确归零（断言用 ≤1e-3 容差检查 0.101s 为 0）、常驻 0.108s 后才开始回归、末帧 resident=1；`animate=false`：激活即时常量、退场即时常量 |
| 手势规格与揭示窗口 | `SignalGestureFor` 揭示窗口断言：Copy 主文 [0.08,0.22]、辅文 [0.14,0.26]、settle=0.34；Screenshot 主文 [0.08,0.22]、辅文 [0.30,0.44]、settle=0.44 |
| 徽记按压复现（真实 `LogoMotion`） | 60fps `Step`：`Press(0)` 与手动 `Pulse(kLogoClickPulse)` + 0.12s `pressed=true` 后释放逐帧能量一致；展翅峰值 >0.37、收翅下沉 < -0.2；保持阶段 `Step` 持续返回 true；结束后返回 false 且能量归零；Hover / Media 立场叠加连续且不越上限；`Reset` 清除未完成复现；既有 `Pulse` 回归 |
| 到达裁决真值表 | 全字段组合（`visible`、`presence` 四态、`quitting`、`immersive_suppressed`、`state` 三态、`morphing`、`entrance_active`、`drag_out_active`、`drop_active`、`hidden_dock`、`phase` 五态、`same_text`、`seconds_since_gesture` 0.299 / 0.300、`failure_toast_active`）：第 1 层优先一切；拖出先于查看；Expanded 四分支；Exiting → ResumeFromExit；Peek / morph / entrance → Defer；进行中同异文与复拍边界；Wake；Start |
| 待呈现槽与新鲜度 | Offer 覆盖并打时间戳；`PendingSignalFresh` 1.199 / 1.200 / 1.201；Take 过期也清空；Clear 后 `has=false` |
| 回隐裁决 | `ShouldQuickRetract` 四布尔 16 组合穷举 |
| Peek / 接管纯函数 | `PeekFormProgress(176,176,332)=0`、`(332,176,332)=1`、单调、基宽=峰宽边界安全；`PeekCompactBrandVisualX(media, pad, base, peek)`：`media=true` 时 B=156 / B=176 均精确等于 `pad+14`，`media=false` 时 `(base-peek)/2 + pad + 12 + (peek-base)/2` 对 B=156 / B=176 均精确等于 `pad+12`（与公式及 9.1 断言一致，消除 10dip 漂移）；`SignalHandoffOverlayAlpha(0)=1`、`(0.12)=0`；`SignalHandoffResidentAlpha(0, 0)=0`、`(0.12, 0)=0`、`(0.28, 0)=1`、`(0, 0.4)=0.4`（从实际常驻透明度起步、不闪没）、`(0.14, 0.4) ≥ 0.4` 且单调、`(1.0, 0.4)=1`；`CompensateMarqueeStart(10, 2.5)=7.5` |
| 截图去重与新鲜度 | `ShouldAcceptScreenshotNotice`：同哈希 8s 内抑制（1.5s、6s 迟到）；A(0)→B(2s)→A(6s) 抑制 A；A(0)→A(8000) 抑制、A(8001) 接受；异哈希接受；16 条容量淘汰最旧。`IsFreshScreenshotWrite`：`event-15000` 接受 / `event-15001` 拒绝 / `event+2000` 接受 / `event+2001` 拒绝 / `event+0` 接受；`MonitorSizesMatch` 单屏、并集、不匹配 |
| 命中几何覆盖 | 176×36×18 覆盖：x ∈ (156,176] 命中 `Expand`；不传覆盖时不命中；仅传 width 时 height / radius 逐字段回退 `MetricsFor(Compact)`；圆角外不命中；既有命中测试默认 0 值零改动通过 |

### 9.2 静态审查清单（对非纯逻辑接入点的强制逐项核验）

| 编号 | 文件 / 位置 | 必须成立的不变量 |
| --- | --- | --- |
| S1 | `island_window.cpp` `SetState` | `CancelActiveSignal` 在读取 `metrics_from_` 之前；Peek 目标先记 `peek_morph_base_w_ = metrics_from_.width`，其余复位 156 |
| S2 | `island_window_signal.cpp` | 进入 Entering 必 `ArmFeedbackTimer`；Entering 截止用 `SignalEnterTotalSeconds(text_start_offset, kind)`（非固定 0.34）；换字必先捕获当前帧 `prev_*_alpha / prev_*_shift`，再以新 `text_start_offset` 重算 `hold_until_` 并重布防；停帧后的 `MergeExtend` 必 `StartFrames + Refresh + ArmFeedbackTimer`（复拍可见）；`BeginExit` 必 `StartFrames + Refresh + ArmFeedbackTimer`；`FinishSignal` 仅 `phase==Exiting` 可重入 |
| S3 | `island_window.cpp` `CanAutoHide` | 含 `phase==Idle && !signal_has_pending_`；`TickIdleWatch` 不改 |
| S4 | `island_window_signal.cpp` Waking | 进入前 `StopHoverAudit` + 杀 `kHoverEnterTimer`；`SetDockHidden(0, 0.30, true)` 强制重启；不调 `RevealFromTop` |
| S5 | `drag_out` / `OnTimer` | 拖出期间定时器早退；收尾 `PumpSignal` |
| S6 | `island_window_draw.cpp` | 分派仅 `signal_phase_ != Idle && state_ == Compact && !morphing_` 与 `morph_from_signal_ && morphing_`（A 路径 `IsPeekLadder()` / B 路径非阶梯），不使用 `from_state_`；信号仅 `entrance_.content >= 0.999` 绘制；不使用 `PushOpacity`；`DrawSignal` 常驻层传 `draw_brand=false, freeze_marquee=true, base_width=layout_width=metrics_.width`，徽记只画一次；`DrawPeekMorph` 的 `base_width` 仅作用于无媒体品牌起点与 `dots_x`，`layout_width` 作用于 `x_offset` 与媒体 `text_right`，两者默认值下逐像素等价；`DrawSignalSnapshot` 的常驻层 alpha 乘 `alpha` 并使用冻结 `layout_width`、徽记用 `brand_alpha = alpha`、文案 alpha 均乘 `alpha`；A 路径 overlay 用 `SignalHandoffOverlayAlpha` 与 `SignalHandoffResidentAlpha(elapsed, snapshot.resident_alpha)` |
| S7 | `arm/onTimer` 时间线 | `SignalCoversResidentContent()` 时不布防 / 不重绘；Entering 进入 / Cancel / Finish 后恢复 `UpdateTimelineTimer()` |
| S8 | 轮播补偿 | Entering 启动冻结；`CancelActiveSignal` 保留冻结；Finish 或交接形变收敛时统一精确补偿 `now - freeze_start` 并清冻结；提示与交接期间所有 `DrawPeekMorph` 调用传 `freeze_marquee=true` 与同一冻结时钟；`Draw()` 顶部置 `marquee_overflow_=false` |
| S9 | 手势触发条件 | `!AnimationsEnabled()` 时不调用 `Gesture / Repeat` |
| S10 | 平台路径 | `SelectClipboardSlot` 单点决定槽位且不回落；候选回退仅限候选图；失败分支写 `fallback_notices` 后必 `PostMessage(kClipboardChanged)`；`ApplyPendingResults` 锁内按代际排水；`Start` 初始化显示器快照；`Clear` 首行无条件代际++；截图库代际在 watcher 事件/界面线程提交时捕获并在 `Clear` 同锁递增与清理，工作线程不读全局代际 |
| S11 | 退出 / 隐藏 | `App::PlayExitAndWait` 首行调 `SetQuitting`；`HideIsland` / `ResetToCompact` 调 `ClearSignal`（含清空 `pending_state_after_handoff_`、快照、轮播冻结并补偿）；`ShowIsland` 清快照与待呈现 |
| S12 | 展开页头 | `failure_toast_active = !toast_text_.empty() && !toast_success_ && toast_until_ > now`；`HeaderGestureOnly` 分支**不调用 `ShowToast`** 且必须触发徽记手势；页头可用宽 80dip |
| S13 | 性能 / 线程 | 不新增 `SetTimer` 调用点（仅复用 `kFeedbackTimer`）、不新增线程、不新增消息号；Holding 静置无 90fps / 250ms 重绘；`OnMediaChanged` 触发的 `UpdateTimelineTimer` 受门控 |
| S14 | 快照与形变排队 | `SetState` 排队入口要求 `AnimationsEnabled() && morph_from_signal_ && morphing_ && next != state_`，记录 `pending_state_after_handoff_` 并返回、无条件清 Expanded 待呈现；`CancelActiveSignal(bool)` 仅在 `signal_phase_ != Idle || morph_from_signal_` 时冻结完整 snapshot（含 `layout_width = 当前 metrics_.width`、`resident_alpha` 与全部 alpha / 位移），保留轮播冻结，`clear_pending` 无条件执行；`OnFrame` 交接收敛时清 `morph_from_signal_` / 快照、统一补偿轮播、再执行排队 `SetState`，**执行后本帧必须令 `busy = true` 或返回 `busy \|\| morphing_`**（防 `StopFrames` 卡死）；减少动效不冻结快照且 `SetState` 立即清空快照 / 排队 |
| S15 | 退场再入接线 | `phase == Exiting` 时必须走 `ResumeFromExit`，起点帧取 `SampleSignalExit(now - exit_started_, exit_start_, animate)` 并完整透传 `width_t / resident_alpha / title_alpha / detail_alpha / title_shift / detail_shift`；**禁止**误调用 `BeginEntering`（width=0）或先 `FinishSignal`；`ResumeFromExit` 必 `StartFrames + Refresh + ArmFeedbackTimer` 且触发手势 |

### 9.3 验收证据映射（A1–A11）

| 判据 | 自动验证 | 静态审查 | 待手工（本次不执行，不冒充已验证） |
| --- | --- | --- | --- |
| A1 / A2 时延 | — | S10 / S11 | 感知端到端时延、截图解码耗时 |
| A3 形态 | 采样 + `InterpolateMetrics` 单测 | S6 | 视觉观感 |
| A4 唤醒回隐 | 裁决 / 接续纯测 | S4 / S2 / S3（含数值核算） | 实际下滑与收回观感 |
| A5 徽记联动 | `LogoMotion::Step` 轨迹 + 揭示窗口断言 | S9 | 18dpi 下实际振翅观感 |
| A6 静默去重 | 纯函数 / 历史表 / 新鲜度用例 | S10 / S11 | 真实系统截图双通道时延 |
| A7 连续事件 | 接缝 / 换字 / 退场再入 / 复拍 / 待呈现用例 | S2 / S6 / S14 | 快速连按观感 |
| A8 状态安全 | 到达裁决真值表 + 命中覆盖 | S1–S15 | 真实窗口层级 / 拖拽手感 |
| A9 性能 | 手势收敛返回 false + 纯采样 O(1) | S2 / S7 / S8 / S13 | 实测帧时间（不做） |
| A10 减少动效 | `animate=false` 采样用例 | S9 / S2 | 系统动效关闭下显示 |
| A11 质量门禁 | Release 构建零警告 + 全量单测通过 | — | — |

### 9.4 构建与测试门禁（编码完成后执行）

- 构建：`cmake --build build --config Release`（现有 `build`，VS 18 2026），`Glasswing` 与 `GlasswingTests` 零警告。
- 测试：`ctest --test-dir build -C Release --output-on-failure` 或运行 `build/Release/GlasswingTests.exe`，既有全部用例与 `RunSignalTests()` 通过。
- 不执行实机运行、UI 自动化与截图验证；A1/A2 感知时延与 9.5 手工清单标注未执行。

### 9.5 待允许后的手工验收清单（不在本次编码验证内执行）

1. 记事本复制文字 → 不展开，显示「已复制」，徽记复现一次按压效果。
2. 浏览器复制图片 → 「已复制 图片」；资源管理器复制 3 个文件 → 「已复制 3 个文件」；Alt+PrtSc 已知按「已复制 图片」。
3. Win+Shift+S 截图 → 仅一次「已截图」，徽记复现一次按压效果；无「已复制」。
4. 自动隐藏成顶端边缘条后复制 → 壳体立即滑出、无裁切、提示显示、无交互时结束约 0.5s 后收回。
5. 提示期移入鼠标 → 平滑进入速览，提示文字淡出、徽记与标题锚点无横向跳动；点击 → 展开无硬切；悬停 160ms 内再点击展开（交接形变中点击被排队，最迟约 0.32s 后执行，记录实际手感）不出现旧字回闪，也无速览内容突现；退场后段（常驻内容已部分回归时）移入鼠标 → 常驻内容续显不闪没。
6. 展开面板时外部复制 → 页头「已复制」，面板保持展开；失败 toast 显示期间不被覆盖、仅徽记轻振。
7. 连续复制相同文本（间隔 <0.30s 与 ≥0.30s）、交替复制文本 / 不同分辨率截图、提示退场途中再复制 → 复拍可见、换字无重叠、退场再入不闪回不缩宽。
8. 托盘关闭灵动岛后复制 / 截图 → 不自动弹出；展开面板复制剪贴板条目 → 仅行内「已复制」+ 徽记手势，不出现第二条提示。
9. 启动时既有历史截图与补扫 → 不出现任何提示；拖出暂存文件期间复制 → 拖出结束后面板仍正常、无重入崩溃。
10. 三套主题、150% 缩放、系统关闭动画下复核。

---

## 10. 专家评审团意见与闭环

### 10.1 第一轮（四位专家独立评审，结论均为「不通过」）

| 视角 | 阻断项摘要 | 闭环位置 |
| --- | --- | --- |
| 交互 / 视觉 / 动效 | 双拍退化与相位算错；接管硬切与 Peek t=0.114；唤醒裁切与延迟；同文案合并与轻拍不可见；双曝光与锚点跳变；轮播冻结；页头 80dip 与失败 toast 优先 | 5.2 / 5.3 / 5.6 / 5.7 / 4.6 / 9.1 |
| 系统架构 / 并发 / 性能 | 停帧后卡 176 宽；退场反向接续；仲裁事实缺失；待呈现语义矛盾；结构计数与 input 漏列；clip 1200 硬约束；Waking 巡检；Holding 重启帧；轮播 / 时间线；截图静默；沉浸抑制 | 6.2 / 5.4 / 6.3 / 6.4 / 7.1 / 4.3 / 4.4 |
| 平台采集 / 隐私 | 通知线程与代际；候选抑制与接管不同源；单点入队；单槽去重与 1.5s 窗；文件夹新鲜度时刻；显示器并发；虚假分辨率；语义边界 | 4.1 / 4.3 / 4.4 / 4.5 / 11 |
| 质量验收 / 边界测试 | 节拍断言恒过；仲裁输入；去重边界；PNG / 闸门纯落点；Exiting 再入 API；证据映射；逐字段命中回退；文件数 | 9.1 / 9.2 / 9.3 / 6.3 / 5.6 |

### 10.2 第二轮复审（四位专家复审结论均为「仍不通过」，本 R2 针对以下阻断项修订）

| 视角 | 第二轮阻断项 | R2 闭环处理 |
| --- | --- | --- |
| 交互 / 视觉 / 动效 | ① 接管分派要求 `state_==Compact`，但 `SetState` 先改 `state_` → 快照分支不可达；② Peek 基宽只归一 t 未归一坐标 → 无媒体锚点漂移 10dip；③ 截图辅文时间线矛盾（0.34s 切 Hold 时 detail 从 0.286 跳到 1，9.1 的 0.40 已满断言错误）；④ Entering 换字缺 prev alpha 与揭示起点；⑤ 退场 Defer 后常驻闪回；⑥ 失败 toast 判据缺 `toast_until_ > now`；⑦ 减少动效 hold_until 应固定 now+1.50 | 5.6 / 6.5 改为按 `signal_phase_ / morph_from_signal_ / from_state_ / to_state_` 分派并给出完整伪代码；`DrawPeekMorph` 引入 `base_width` 并增加 `PeekCompactBrandVisualX` 纯函数测试（B=156/176 锚点均为 pad+12 / pad+14）。5.2 / 6.2 用统一 `SampleSignalActive` + `SignalActiveSettled` + `SignalEnterTotalSeconds`，Entering 持续到文案全部落定（Copy 0.34 / Screenshot 0.44），接口不再有 0.34 固定硬编码与 0.40 已满错误断言。换字用 `prev_*` 实际 alpha 与 `text_started_` 独立重演，Entering / Holding 共用；零重叠证明写入 5.2。退场中改为 `ResumeFromExit` 从当前退场帧反向接续（不缩宽、不闪回，5.4 / 5.6 / 6.2#9），测试断言 elapsed=0 逐项连续。S12 补 `toast_until_ > now`。减少动效 `hold_until = now + 1.50`。 |
| 系统架构 / 并发 / 性能 | ① 接管分派不可达；② 快照在链式第二次 `SetState` 被清 → 旧字硬切；③ 图片失败分支无 PostMessage，fallback 无消息驱动；④ `Clear` 空表早退代际不增；⑤ Waking `SetDockHidden` 同目标早退；⑥ Entering 换字无组合采样契约 | 分派与快照生命周期见上；快照保留到形变链收敛或硬清（5.6 / 6.2#10 / S14）。4.3 / 8 规定失败分支 return 前写 `fallback_notices` 并 `PostMessage(kClipboardChanged)`，仅候选图回退（非候选已 UI 发过，不重复）。4.3 `Clear` 首行无条件 `++capture_generation_`、锁内清 fallback 与 notices；`ApplyPendingResults` 逐条比对代际。5.5 / 6.4 `SetDockHidden(0, 0.30, /*force_restart=*/true)` 强制重设起点与时长。`SampleSignalActive` 统一表达 Entering / 换字 / 反转。 |
| 平台采集 / 隐私 | ① 失败分支缺唤醒且回退可能重复（非候选 / 候选叠加）；② 剪贴板 `Clear` 未无条件代际；③ 显示器快照未明确 `Start` 初始化 | 4.3 回退表逐路径限定「仅候选图 + UI 已抑制」并规定失败分支必须 Post；回退与 Clear 在同锁内完成代际判定；4.5 / 6.4 明确 `ClipboardHistory::Start` 首次 `RefreshMonitorSizes()`，`WM_DISPLAYCHANGE` 再刷新。 |
| 质量验收 / 边界测试 | ① Entering→Holding 相位接缝矛盾且兜底定时器必然触发跳变；② `SampleSignalHold` 无旧文案起点参数；③ 未来写入时间规则缺失；④ 非阻断：轨迹测试与手势表互校、补静态项、`RunSignalTests` 返回计数、A1/A2 证据映射不得写单测、手工清单补全、`inline` | 统一 `SampleSignalActive` + `SignalActiveSettled` + `SignalEnterTotalSeconds` 并增加接缝零差断言；换字用例覆盖旧 alpha=0.4 / 0.057 且断言 elapsed=0 连续；4.4 明确未来写入容差 `[event-15000, event+2000]` 及四边界用例；9.1 轨迹与 `SignalGestureFor` 互校并收紧容差；9.2 增至 S1–S14；`RunSignalTests()` 返回 `{checks, failures}`；9.3 A1/A2 自动验证改「—」；9.5 增条目 8/9；4.1 显式 `inline`。 |

### 10.3 第三轮复审记录（平台视角通过；交互 / 架构 / 质量仍有阻断，本 R3 闭环如下）

| 视角 | 第三轮结论 | 阻断项 / 建议 | R3 闭环处理 |
| --- | --- | --- | --- |
| 交互 / 视觉 / 动效 | 仍不通过（4 项） | ① `prev_shift` 恒 `-3·out`，换字 / 退场瞬间 3dip 瞬跳；② 链式 Peek→Expanded 快照闪回 / Peek 内容消失；③ `base_width` 误套到 `x_offset` 与媒体 `text_right`（原用 `metrics_.width`），破坏默认等价与媒体标题区；④ 退场后段取消时 `resident_alpha > 0` 被丢弃导致常驻闪没；非阻断：Hover 截图首拍触顶、`SetDockHidden` 勿重置 `idle_from_` | 5.2 / 6.3 增加 `prev_title_shift / prev_detail_shift`，位移按 `prev_shift + (-3 - prev_shift)·out` 连续过渡并纳入断言。5.6 引入 `OutgoingComposite` 合成快照：链式 `SetState` 冻结当前 Ladder 合成 `{peek_t, base_width, content_alpha, snapshot, overlay_alpha}`，不依赖 `from_state_`、不重置 alpha、不画 t=1，`morph_t=0` 与当时屏幕逐项相等。6.5 明确 `DrawPeekMorph` 仅无媒体品牌起点与 `dots_x` 用 `base_width`，`x_offset` / 媒体 `text_right` 保持 `metrics_.width`，默认 156 逐像素等价。`SignalSnapshot` 保存 `resident_alpha`；`SignalHandoffResidentAlpha(elapsed, start_resident)` 从实际值起步，B 路径快照含常驻层。5.3 注明 Hover 截图首拍触顶平顶；5.5 注明强制重启不改 `idle_from_`。 |
| 系统架构 / 并发 / 性能 | 仍不通过（1 项阻断 + 2 建议） | ① 链式 Peek→Expanded：`from_state_==Compact` 以 `ContentOutAlpha(0)=1` 重画快照导致旧字闪回；`from_state_==Peek` 走 `DrawState(Peek)` 固定 t=1 导致速览内容突现；建议：`ObserveClipboardImage` 固定成功后再次 Post；Waking 接管时 `resident_alpha=1` 的空屏风险 | 5.6 / 6.2#10 / 6.5 改为 `OutgoingComposite`（Ladder 冻结中间态）统一放假分派，彻底移除 `from_state_` 与 `DrawState(Peek)` t=1 路径（S6 / S14）。4.4 明确先登记通知 Post、固定成功后再入 pending 并再次 Post（两次 Post 幂等，通知只入队一次）。A 路径 `SignalHandoffResidentAlpha` 以 `start_resident_alpha` 起步且 `DrawSignalSnapshot` 含常驻层，消除 Waking / 退场后段接管空屏。 |
| 平台采集 / 隐私 | **通过** | 非阻断：明确 `has_text` / `has_valid_png` 含义；fallback 与 generation 同锁读取；clip 行数复核 | 4.1 补 `has_text`（非空且 HasVisibleText）与 `has_valid_png`（签名 + IHDR 通过）；4.3 明确后台任务提交时在 UI 线程捕获 generation 并值传递，工作线程不跨线程读；7.1 保留 ≤1200 实施前硬复核。 |
| 质量验收 / 边界测试 | 仍不通过（2 项阻断 + 建议） | ① S 清单漏退场再入接线（S15）、停帧 `MergeExtend` 重启帧、`MergeSwap` 先捕 prev、`HeaderGestureOnly` 不调 `ShowToast` 但必触发手势；② `SignalActiveInput` 缺 `prev_shift`，换字 / 退场位移不连续且未断言；非阻断：9.1 类型笔误、退场再入补 0.02 / 0.20 起点、行数实测（input 888、tests 1970）、容差措辞、A4 数值核算非自动验证 | 9.2 增 S15 并扩写 S2 / S6 / S12 / S14；5.2 / 6.3 增 `prev_title_shift / prev_detail_shift` 并写入 9.1 换字与三起点退场再入学例；9.1 修正 `(0.43,0.43,Screenshot)` 类型、补退场 0.02 / 0.10 / 0.20 与位移断言；7.1 行数按实测更新（`island_window.cpp` 854、`island_window_input.cpp` 888、`tests.cpp` 1970）；5.3 容差与互校措辞修正；9.3 A4 数值核算移至静态审查。 |

### 10.4 第四轮复审记录（交互 / 架构 / 质量均「仍不通过」，本 R4 闭环）

| 视角 | 第四轮阻断项 | R4 闭环处理 |
| --- | --- | --- |
| 交互 / 视觉 / 动效 | ① 链式 `OutgoingComposite` 中 `DrawPeekMorph` 的 `x_offset` / 媒体 `text_right` 仍用实时宽度，outgoing 淡出期间横移约 34dip；② `PeekCompactBrandVisualX` 媒体分支公式误多加 `(base-peek)/2`，与断言矛盾；非阻断：三次 SetState 需累计 alpha、`DrawSignalSnapshot` 常驻乘 alpha、签名不一致 | 5.6 / 6.2#10 取消 `OutgoingComposite` 链式方案：`morph_from_signal_ && morphing_` 期间的新 `SetState` 一律记录 `pending_state_after_handoff_` 排队，待交接形变收敛后再执行稳定态形变——从根上不存在链式叠加、累计 alpha 与中间态回闪。B 路径 `SignalSnapshot` 冻结 `layout_width = 取消瞬间 metrics_.width`，`DrawPeekMorph` 新增独立 `layout_width` 参数用于 `x_offset` / 媒体 `text_right`，outgoing 用冻结值不横移；`DrawSignalSnapshot` 明确常驻 alpha × `alpha`、徽记 `brand_alpha = alpha`、文案 alpha × `alpha`。`PeekCompactBrandVisualX` 修正为 `media ? pad+14 : (base-peek)/2 + pad + 12 + (peek-base)/2`（无媒体恒 pad+12、有媒体恒 pad+14），公式与 9.1 断言一致。`CancelActiveSignal` 统一为单参 `bool clear_pending`。 |
| 系统架构 / 并发 / 性能 | ① 更深链式（Peek 交接中点按 / Expanded 形变中 Dismiss）会以新 `morph_t` 让 outgoing 回亮为 1 且丢 incoming；② Ladder 出向徽记无 `brand_alpha` 不随淡出；非阻断：签名、轮播冻结矛盾、减少动效清标志 | 同 5.6 队列化 `SetState`：交接形变最多 0.32s 内新状态请求被保留并在落稳后执行，不叠加形变、不回亮、不丢 incoming；减少动效不进入交接冻结并在 `SetState` 立即清快照 / 排队。`DrawPeekMorph` 新增 `brand_alpha`（默认 1），B 路径快照徽记按 `alpha`、A 路径实况徽记 `brand_alpha=1`。轮播冻结统一为「贯穿提示与交接，交接形变收敛时统一补偿」，`CancelActiveSignal` 保留冻结、移除矛盾表述。6.4 表与 6.2 / 5.6 签名统一。 |
| 质量验收 / 边界测试 | ① `PeekCompactBrandVisualX` 媒体分支公式与 9.1 断言矛盾；非阻断：退场旧主文 0.101s 归零措辞、`prev_*_shift` 注释、draw 行数 | 5.6 修正公式并同步 9.1 断言（media B=156/176 均 `pad+14`，非 media 均 `pad+12`）；9.1 退场容差改为「u=0.42 即 0.1008s 精确归零，0.101s 用 ≤1e-3 容差断言」；6.3 注释改为「起始位移，输出为插值后的当前位移」；7.1 draw 估算约 764。 |

### 10.5 第五、六轮复审与最终结论

| 轮次 | 评审视角 | 结论 | 结论摘要 |
| --- | --- | --- | --- |
| 复审 5 | 质量验收 / 边界测试 | **通过** | 品牌公式与断言一致、退场容差与注释修正、S6 / S8 / S14 覆盖 `layout_width` / `brand_alpha` / 排队与轮播冻结、行数与证据映射自洽（建议 S11 补清排队已在最终稿落实） |
| 复审 5 | 交互 / 视觉 / 动效 | 仍不通过（1 项） | 排队 `SetState` 在 `OnFrame` 收敛处执行后需置 `busy`，否则 `StopFrames` 使新形变卡在 `morph_t=0` |
| 复审 5 | 系统架构 / 并发 / 性能 | 仍不通过（1 项） | 同上；另建议 `CancelActiveSignal` 仅信号态冻结、排队入口要求 `AnimationsEnabled()`、无条件清 Expanded 待呈现、减少动效清标志 |
| 复审 6 | 交互 / 视觉 / 动效 | **通过** | 最终补丁已明确执行排队 `SetState` 后本帧 `busy = true` 或返回 `busy \|\| morphing_`；排队入口、普通切换即时性、Waking 帧值、9.5 手感项与注释均闭环，无新矛盾 |
| 复审 6 | 系统架构 / 并发 / 性能 | **通过** | 停帧阻断闭合；排队语义（`AnimationsEnabled()`、仅信号态冻结、无条件清待呈现、Waking 帧值、硬清清排队）自洽；`layout_width` 冻结、`brand_alpha`、A/B 分派、轮播补偿与结构预算均成立，实现按 S1–S15 逐项核验 |
| 复审 3 | 平台采集 / 隐私 | **通过** | 回退唯一性与唤醒、Clear 无条件代际、Start 显示器快照、去重 / 新鲜度 / 尺寸边界全部闭环 |

**专家评审团最终裁决：方案复审通过（交互 / 视觉 / 动效、系统架构 / 并发 / 性能、平台采集 / 数据语义 / 隐私、质量验收 / 边界测试四个视角全部通过）。待用户确认后进入编码阶段。**

---

## 11. 风险、已知边界与待确认

1. **托盘「显示灵动岛」关闭时绝不自动弹出**：「已隐藏」仅指闲置自动收起到顶端边缘条；托盘关闭是用户明确选择，信号不得覆盖。
2. **展开面板内外部信号只显示页头主文「已复制 / 已截图」**（80dip 限制）；失败 toast 显示期间不覆盖，仅触发徽记手势。
3. **剪贴板通道截图固定文件失败仍提示「已截图」**：截图事实已在剪贴板成立，库内缺条目由既有日志暴露。
4. **同画面 8s 内重复只提示一次**：吸收双通道重复；有意在 8s 内连续截同一静态画面时第二次不提示。
5. **已知系统语义边界**（不改现有截图识别规则，仅记录）：
   - Alt+PrtSc 活动窗口截图在 explorer 非整屏尺寸下按普通图片复制处理 → 「已复制 图片」；
   - Game Bar 保存到 `Videos\Captures` 而非截图文件夹的截图不进入截图库、无「已截图」提示；
   - 截图工具打开旧图后 Ctrl+C 仍按进程名判定为截图 → 「已截图」；
   - 运行期间向系统截图文件夹写入的非截图位图（写入时间在 `[event-15s, event+2s]` 内）会按文件夹通道提示「已截图」，与截图库既有收录语义一致；
   - Office 等应用一次复制可能触发多次 `WM_CLIPBOARDUPDATE`，本方案按每次事件独立提示，不做同源合并（与现有历史捕获一致）。
6. **编码确认**：专家评审团复审全部通过后，待用户确认本方案方可进入编码。
