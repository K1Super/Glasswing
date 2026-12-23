# PresenceController 契约（T2.0 冻结）

> 依据：`docs/top-tier-production-plan.md` v1.6 的 D3.3（呈现模型）、7.1-1（Entering 内重复 Show 不重置进度）、
> 附录 E（阶段 2 新增符号）、G2a（转换表全函数单测、转发壳等价断言）
> 性质：阶段 2 实现的唯一契约。任何偏离必须先修订本文并重新评审，不得在实现中静默改写。
> 冻结时间：2026-12-24。实现：T2.1；旧 API 删除：阶段 3 末（T3.9）。

## 1. 范围与边界

- `PresenceController` 只负责呈现三轴与入场/退场时间推进：状态、运动类型、进度、完成边沿。
- 不持有 `HWND`、不调用 `ShowWindow`/`SetWindowPos`/`Render`/`OnRevealFrame`，不做 DPI 与几何换算。
- 宿主（`CompositedWindow`）把事件翻译为控制器调用，并按返回的副作用集合执行窗口动作。
- 控制器是纯确定性状态机：同一事件序列与时间序列必须得到同一结果（单测直接驱动，不建窗口）。

## 2. 类型

```cpp
enum class PresenceState { Hidden, Entering, Shown, Leaving };
enum class MotionKind { None, Reveal, Slide };

struct PresenceAxes {
    PresenceState state{PresenceState::Hidden};
    MotionKind motion{MotionKind::None};
    float reveal_progress{1.0f};  // 仅 Reveal 使用，1 为完整形态
    float slide_offset{0.0f};     // 仅 Slide 使用，1 为完全隐藏位置
    float hold_offset{0.0f};      // 长期位移，不参与 presence 与交互资格
};

struct RevealSpec {
    POINT anchor{};
    float start_scale{motion::timing::kRevealStartScale};
    bool scale_content{true};      // false 为纯淡入，几何全程完整尺寸
    float duration_seconds{motion::timing::kRevealInSeconds};
};

struct SlideSpec {
    int hide_offset_px{0};
    float duration_seconds{motion::timing::kSlideInSeconds};
};

struct ShowRequest { std::variant<RevealSpec, SlideSpec> motion; bool immediate{false}; };
struct ExitSpec { float duration_scale{1.0f}; float duration_seconds{0.0f};
                  int hide_offset_px{0}; bool immediate{false}; };
```

- `RevealSpec.anchor` 只用于宿主的几何计算；控制器只保存最近一次锚点供宿主读取，不参与状态判定。
- `ExitSpec.duration_seconds <= 0` 时按运动类型取默认：Reveal `kRevealOutSeconds`，Slide `kSlideOutSeconds`。
  `duration_scale` 同时压缩 Reveal 与 Slide 的本次时长（沉浸抑制快速收回）。

## 3. 事件与副作用

事件均为全函数；转换表未列组合 = 忽略且不改写状态（返回空副作用）。

```cpp
enum class PresenceEffect : unsigned {
    None = 0,
    PositionFirstFrame = 1u << 0,  // 宿主按当前进度定位并绘制首帧（Reveal 入场）
    ShowWindow         = 1u << 1,  // 宿主 ShowWindow(SW_SHOWNOACTIVATE)
    HideWindow         = 1u << 2,
    RequestFrames      = 1u << 3,
    StopFrames         = 1u << 4,
    ApplyBounds        = 1u << 5,  // 仅跟随锚点/尺寸，重绘一次
    ResetMouseTracking = 1u << 6,
    RestoreEffectiveDpi= 1u << 7,  // 结束呈现后有效 DPI 回到宿主 DPI
    NotifyHidden       = 1u << 8,  // Host OnRevealEnded，每次进入 Hidden 只发一次
};

struct PresenceOutcome {
    PresenceEffect effects{PresenceEffect::None};
    bool state_changed{false};
    bool immediate_complete{false};  // ShowNow/HideNow 直接收敛
};
```

| 当前 | 事件 | 守卫 | 结果 | 副作用 |
| --- | --- | --- | --- | --- |
| Hidden | Show(Reveal) | — | Entering / Reveal | PositionFirstFrame + ShowWindow + RequestFrames |
| Hidden | Show(Slide) | — | Entering / Slide | ShowWindow + RequestFrames |
| Hidden | ShowNow | — | Shown / None | StopFrames（若在跑）+ RestoreEffectiveDpi + ApplyBounds |
| Hidden | Hide / HideNow | — | Hidden | 无（幂等） |
| Hidden | QuitBegin | — | Hidden | 无（宿主清空延迟队列） |
| Shown/Entering | QuitBegin | — | Leaving | RequestFrames（宿主置退出标志） |
| Entering | Show(同 Motion) | — | Entering | PositionFirstFrame（Reveal）/ 无（Slide）；更新目标参数，不重置进度 |
| Entering | Show(异 Motion) | — | Entering | PositionFirstFrame（切到 Reveal 时）；进度按比例映射 |
| Entering | ShowNow | — | Shown / None | StopFrames + ApplyBounds |
| Entering | Resume | — | Entering | 无 |
| Entering | SlideCompleted | 位移到目标 | Shown / None | 无 |
| Entering | RevealCompleted | 进度到完整 | Shown / None | 无 |
| Entering | Hide(duration) | — | Leaving | RequestFrames（Reveal 同时 PositionFirstFrame） |
| Entering | HideNow | — | Hidden | StopFrames + HideWindow + ResetMouseTracking + RestoreEffectiveDpi + NotifyHidden |
| Shown | Show | — | Shown | ApplyBounds（只跟随锚点/尺寸） |
| Shown | ShowNow | — | Shown | ApplyBounds |
| Shown | Resume | — | Shown | 无 |
| Shown | Hide | — | Leaving | RequestFrames；若为 Reveal 从当前不透明度接续 |
| Shown | HideNow | — | Hidden | 同 Entering HideNow |
| Leaving | Show | — | Entering | PositionFirstFrame + ShowWindow + RequestFrames |
| Leaving | ShowNow | — | Shown | StopFrames + ApplyBounds + RestoreEffectiveDpi |
| Leaving | Hide | — | Leaving | 无（幂等） |
| Leaving | HideNow | — | Hidden | StopFrames + HideWindow + ResetMouseTracking + RestoreEffectiveDpi + NotifyHidden |
| Leaving | QuitBegin | — | Leaving | 无 |
| Leaving | Resume | — | Leaving | 无 |
| Leaving | SlideCompleted | 位移到隐藏位置 | Hidden | StopFrames + HideWindow + ResetMouseTracking + RestoreEffectiveDpi + NotifyHidden |
| Leaving | RevealCompleted | 不透明度归零 | Hidden | 同上 |
| Shown/Entering | Suppress | 非拖出模态 | Leaving | RequestFrames + 时长压缩 |
| Hidden/Leaving | Suppress | 非拖出模态 | 保持 | 无（幂等） |
| 任意 | DpiChanged | — | 保持 | 无（宿主决定有效 DPI） |
| 任意 | DisplayChanged | — | 保持 | 无 |
| 任意 | HoldOffset | 可见 | 保持 | RequestFrames |
| 任意 | HoldCompleted | — | 保持 | 无 |
| 任意 | Destroy | — | Hidden / None | StopFrames + HideWindow + ResetMouseTracking（不结算，不发射 NotifyHidden） |

说明：

- `MarkShown()` 是 Slide 入场的“即刻可交互”边沿（旧 API 转发）：Entering/Slide → Shown，**保留** Slide 运动继续推进；
  运动完成时只把 `MotionKind` 收敛为 `None`，不再发射 SlideCompleted 改状态。
- `NotifyHidden` 由控制器在“帧推进完成 → Hidden”的路径置位；宿主在同一帧只调用一次 `OnRevealEnded`。
- `Destroy` 行按现状“不结算”：窗口析构路径自行释放宿主资源；这与 D3.3 表脚注一致（销毁不再触碰外部对象）。
- `ShowNow` 与 `HideNow` 之外的事件不得直接改写 `PresenceState::Hidden`。

## 4. 可交互资格

| 组合 | 可交互 |
| --- | --- |
| Entering + Slide | 是（等价旧路径 `SlideIn` 后立即 `MarkShown`） |
| Entering + Reveal | 否 |
| Shown | 是 |
| Leaving / Hidden | 否 |

- `hold_offset` 任何取值都不改变资格。
- 旧 `presence()` 映射：Hidden→Hidden；Entering+Reveal→Appearing；Entering+Slide→Shown；Shown→Shown；Leaving→Leaving。
- `presented()`（旧）= Entering 或 Shown；`leaving()` = Leaving。
- 退场期命中保持 `HTTRANSPARENT`（`leaving()` 为真即穿透，含 Slide 退场）。

## 5. 时间推进与完成边沿

`Step(now)` 是唯一推进入口，返回：

```cpp
struct PresenceStep {
    bool animating{false};
    bool reveal_completed{false};
    bool slide_completed{false};
    bool changed{false};   // 进度或状态发生可见变化，宿主需要重绘
    PresenceEffect effects{PresenceEffect::None};  // 完成帧需要宿主执行的副作用
};
```

- Reveal 入场：`unit = EaseOutCubic(ElapsedUnit(elapsed, duration))`；
  `reveal_progress = from + (1-from) * unit`（纯淡入恒为 1）；`reveal_alpha = alpha_from + (1-alpha_from) * ClampUnit(unit / kRevealFadeAt)`。
- Reveal 退场：`unit = EaseInCubic(ElapsedUnit(elapsed, duration))`；`reveal_progress = from * (1-unit)`（纯淡入恒为 1）；
  `reveal_alpha = RevealAlpha(alpha_from, unit)`。
- Slide 入场：`slide_offset = from * (1 - EaseOutCubic(unit))`；退场：`slide_offset = from + (1-from) * SmoothStepUnit(unit)`。
- 完成条件：`unit >= 1`。Slide 完成判定按目标归一化比例：Entering 目标 0，Leaving 目标 1（以 1e-3 为容差复核）。
- HideNow / Destroy / 切换 MotionKind 的帧内不发射完成事件（D3.3 明文）。
- 退场途中重新 Show：Reveal 从当前进度与不透明度接续；Slide 从当前位移接续，不回到端点。

## 6. 进度映射（Entering 内切换 MotionKind）

- 归一化完成度 `p`：Reveal 为 `(progress - from) / (1 - from)`（`from>=1` 时取 1）；Slide 为 `1 - offset`。
- Slide → Reveal：`progress = start + (1-start) * p`，`alpha` 保持当前值作为 `alpha_from`（不跳变）。
- Reveal → Slide：`offset = 1 - p`，`from` 设为当前 offset，按新时长从当前位置继续。
- 映射后立即按新运动计算下一帧，不回到起点。

## 7. EntranceTimeline 接口（仅冻结，不改实现）

现有 `ui/core/motion/entrance_timeline.h` 已提供阶段 2 需要的全部能力；阶段 3 T3.0 只做常量外移与注入，
不改下列签名与语义：

```cpp
struct EntranceSpec { float shell_ms; float content_delay_ms; float content_ms;
                      float content_exit_ms; float item_stagger_ms; int item_stagger_max;
                      float shell_delay_ms; float exit_shell_ms; };
struct EntrancePhases { float shell; float content; float elapsed_seconds; bool finished; };

class EntranceTimeline {
public:
    explicit EntranceTimeline(EntranceSpec spec = {});
    void Start(EntranceDirection direction, double now, bool animate, float time_scale = 1.0f);
    void Reverse(double now, int item_count, float time_scale = 1.0f);
    void Stop();
    EntrancePhases Sample(double now) const;
    float RemainingShellSeconds(double now) const;
    float ItemProgress(int index, const EntrancePhases& phases) const;
    bool active() const;
    EntranceDirection direction() const;
};
```

- 契约点：`Start`/`Reverse` 支持 `time_scale` 压缩；`Reverse` 从当前值接续；`Sample` 纯函数；
  `RemainingShellSeconds` 非退场或已完成返回 0。
- EntranceTimeline 与 PresenceController 是两条正交时间线：前者驱动内容/壳体（Island/Dock 自有 `OnFrame`），
  后者驱动窗口可见性与滑动/缩放；二者通过宿主的帧循环同帧推进，禁止互相写状态。

## 8. 旧 API 转发边界（阶段 2 保留，阶段 3 末删除）

| 旧 API | 转发到 | 等价性说明 |
| --- | --- | --- |
| `RevealIn(anchor, scale, duration)` | `Show(Reveal{anchor, scale, true, duration})` | 单次入场序列等价（PositionFirstFrame → ShowWindow → RequestFrames） |
| `RevealFadeIn(anchor, duration)` | `Show(Reveal{anchor, 1, false, duration})` | 几何全程完整尺寸，仅不透明度 |
| `RevealOut()` | `Hide(ExitSpec{})` | 从当前进度反向，时长 `kRevealOutSeconds` |
| `RevealOutNow()` | `HideNow()` | 停帧 → 隐藏 → OnRevealEnded |
| `SlideIn(offset, duration)` | `Show(Slide{offset, duration})` + 宿主随后 `MarkShown()` | 入场立即可交互（7.1-3 收敛后与可见性同源） |
| `SlideOut(duration, offset)` | `Hide(ExitSpec{duration, offset})` | 从当前位移接续 |
| `MarkShown()` | `MarkShown()`（Entering/Slide → Shown） | 保留滑动继续推进 |
| `Show(int command)` | `ShowNow()` | 直接收敛到完整形态并绘制 |
| `Hide()` | `HideNow(notify=false)` | 现状不调用 OnRevealEnded |
| `presence()` | 按第 4 节映射 | 调用点不改 |
| `presented()/leaving()` | 由控制器派生 | 调用点不改 |

重复 Show 按 7.1-1 登记：Entering 内再次 Show 只更新目标（Reveal 不重置进度），**不要求**与旧路径等价；
以本文转换表用例覆盖。

## 9. 不变量

1. `state != Hidden` ⇔ 宿主窗口 `IsWindowVisible`（位移与 hold 不参与）。
2. `NotifyHidden` 每次进入 Hidden 至多一次；HideNow/Destroy 先停帧后隐藏。
3. 完成事件只由 `Step` 在满足完成条件时发射；状态与进度在同一临界调用内一致。
4. `MotionKind::None` 时 `reveal_progress` 必须为 1 或 `slide_offset` 必须为 0（由转换与完成路径保证）。
5. 控制器不依赖系统时钟：所有事件显式传入 `now`。

## 10. 契约评审记录

评审方式：逐条对照 v1.6 D3.3 表、7.1-1 登记、现状 `composited_window_animation.cpp` 行为与调用点清单；
结论必须能由第 3 节表格与单测直接复现。

| 条款 | 现状行为 | 契约结论 | 依据 |
| --- | --- | --- | --- |
| 三轴正交 | presence_ 与 slide_ 双状态并存 | 合并为 state + motion，禁止双状态 | D3.3；G2 |
| Entering 重复 Show | BeginReveal 复位进度与透明度 | 只更新目标，Reveal 不重置进度 | 7.1-1（已登记行为变更） |
| Slide 入场可交互 | SlideIn 后调用方立即 MarkShown | Entering+Slide 即可交互；presence() 映射 Shown | 第 4 节；调用点 100% 成对 |
| Slide 完成收敛 | 完成时 slide_=Rest，presence 保持 Shown | SlideCompleted 把 state 收敛 Shown、motion=None | 7.1-3 |
| Reveal 退场时长 | 固定 kRevealOutSeconds | ExitSpec 可覆盖并支持 duration_scale | D3.3 Suppress 行 |
| 退场期穿透 | presence Leaving 或 slide Leaving | 统一由 leaving() 判定 | D3.3 不变量 2 |
| 隐藏通知 | RevealOutNow/动画结束调用 OnRevealEnded；Hide/Destroy 不调用 | NotifyHidden 仅在 HideNow/完成路径；Destroy 不结算 | 现状 + D3.3 Destroy 行 |
| 呈现几何 | reveal_progress 驱动窗口矩形与视觉缩放 | 控制器只给进度，宿主换算 | D3.3 副作用列 |
| 完成事件发射者 | StepReveal/StepSlide 内部收敛 | 仅 FrameDriver::Step 链上的控制器 Step 发射 | D3.7 SlideCompleted 发射者 |
| EntranceTimeline | 已实现并稳定 | 仅冻结接口，不改语义 | 第 7 节 |
| 旧 API 转发 | 27 个调用点 | 阶段 2 全部保留，内部委托；阶段 3 删除 | 附录 E；7.2 回退 |

评审结论：**通过（冻结）**。阶段 2 实现若与本文冲突，以本文为准并先修订本文；
阶段 3 删除旧 API 时只允许删除第 8 节左列符号，不得改动控制器语义。
