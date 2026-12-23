# 阶段 2 渲染与窗口基类审计记录

> 依据：`docs/top-tier-production-plan.md` v1.6 阶段 2、G2a；契约：`docs/presence-controller-contract.md`
> 记录时间：2026-12-24。全部结论以代码位置与用例名为准，不引用实机运行。

## 1. 任务落地对照

| 任务 | 产物 | 验收证据 |
| --- | --- | --- |
| T2.0 | `docs/presence-controller-contract.md`（含转换表、可交互资格、EntranceTimeline 接口、转发边界、契约评审记录） | 契约第 10 节评审表 |
| T2.1 | `ui/core/window/presence_controller.h/.cpp`；`CompositedWindow` 旧 API 全部转发 | `presence_tests.cpp` 15 组用例；`composited_window_animation.cpp` 旧 API 实现仅剩事件翻译 |
| T2.2 | `ui/core/window/frame_driver.h/.cpp`；`CompositedWindow::DrawNow/StepDraw`；`frame_scene_kind` | `TestFrameDriver`、`TestShouldContinueFrame`；第 3 节直调点清单 |
| T2.3 | `ui/core/render/render_backend.h/.cpp`（失败策略、SurfaceBroker、RenderBackend、ILayerHost）；窗口默认后端 `WindowBackend` 与 `CompositorLayerHost` | `TestDrawFailurePolicy`、`TestDrawFailureScope`、`TestSurfaceBroker` |
| T2.4 | `ui/core/render/resource_cache.h`；Painter 文本布局改为全维度键 + 分桶 LRU | `TestResourceCache`；`Painter::LayoutFor` 键含 usage/宽/高/对齐/段落/截断 |
| T2.5 | `ui/core/render/painter_layers.h`；`Painter::EndFrame` 断言、`BeginSubsurfaceFrame/EndSubsurfaceFrame` | `TestLayerStack`、`TestSubsurfaceFrameAllowed` |
| T2.6 | FrameClock RAII 订阅与 NotifyTarget（阶段 1 落地）+ 帧续驱谓词 | `TestFrameClockSubscription`、`TestShouldContinueFrame` |
| T2.7 | `ui/core/metrics/layout_metrics.h`；`VisitThemeTokens` 单一字段遍历源；`hover_id.h`；`scripts/check-metrics.ps1` | `TestThemeTokenTraversal`（逐字段扰动 32 项）、`TestHoverId`、metrics check OK |

## 2. A9 帧循环清单

| 入口文件:行 | FrameScene 构造点 | 用例名 | 备注 |
| --- | --- | --- | --- |
| `src/ui/core/window/composited_window.cpp` `msg::kFrameTick` 分支 | `composited_window_animation.cpp` `AdvanceFrame` | `TestShouldContinueFrame` | 积压节拍先合并再推进 |
| `src/ui/core/window/composited_window.cpp` `WM_TIMER kFrameTimerId` | 同上 | 同上 | 节拍线程不可用时的定时器回退 |
| `src/ui/core/motion/frame_clock.cpp` `Run` 投递 `kFrameTick` | 同上 | `TestFrameClockSubscription` | 订阅 RAII 与退订 |
| `src/ui/overlay/menu_window.cpp`（无自有循环） | 基类 AdvanceFrame，`frame_scene_kind()=Menu` | `TestShouldContinueFrame` | 阶段 2 判定集合 |
| `src/ui/overlay/tooltip_window.cpp`（无自有循环） | 同上，`Tooltip` | 同上 | 阶段 2 判定集合 |
| `src/ui/taskbar/preview/preview_window.cpp` `OnFrame` | 基类 AdvanceFrame，`frame_scene_kind()=Preview` | 同上 | 内容自驱计入 `content_animation` |
| `src/ui/island/island_window.cpp` `OnFrame` | 基类 AdvanceFrame，`Generic` | 同上 | 阶段 3 按类别细分 |
| `src/ui/taskbar/dock/dock_window.cpp` `OnFrame` | 基类 AdvanceFrame，`Generic` | 同上 | 阶段 3 按类别细分 |

帧停止判定：`ShouldContinueFrame(FrameScene, now)` 为纯函数；隐藏恒停；可见时等价于
`reveal_active | slide_active | theme_transition | content_animation | dirty_pending | bounds_pending | exit_pending`。
`governance_tests.cpp` 穷举 8 个布尔量的 256 种组合逐一断言。

## 3. 直调点清单（9 处）

| 原调用点 | 改为 RequestDraw 的 dirty | 验证方式 |
| --- | --- | --- |
| `CompositedWindow::Show` | `Content` | 静态审计 + `ShowNow` 转换表用例 |
| `ApplyRevealBounds` | `Presentation` | 转换表用例 + 静态审计 |
| `AdvanceFrame` 帧末 | `Content`（`StepDraw` 统一兑现） | `TestFrameDriver` |
| `WM_SIZE` | `Geometry` | 静态审计（帧内登记/帧外立即绘制） |
| `WM_DPICHANGED` | `Geometry|Theme` | 静态审计 |
| `WM_DISPLAYCHANGE` | `Geometry` | 静态审计 |
| `WM_TIMER kDeviceRetryTimerId` | `Content` | 静态审计 |
| `WM_DWMCOMPOSITIONCHANGED` | `Theme` | 静态审计 |
| `Refresh` | `Content` | 98 处调用点语义不变；帧内只登记 |

`Render()` 仅由 `FrameDriver::Step` 调用（`StepDraw` 是唯一入口）；绘制中再次请求只保留脏标记。

## 4. A10 失败策略清单

| 域 | 连续次数 | 动作 | 用例名 |
| --- | --- | --- | --- |
| Surface | 1..2 | RebuildSurface | `TestDrawFailurePolicy` / `TestDrawFailureScope` |
| Surface | ≥3 | FallbackBackend（仅一次） | 同上 |
| Target | 1..2 | RebuildTarget | 同上 |
| Target | ≥3 | RebuildDevice | 同上 |
| Device | 1..2 | RebuildDevice | 同上 |
| Device | ≥3 | FallbackBackend | 同上 |
| Content | 任意 | Ignore | 同上 |
| 任意 | 代际不匹配 | Ignore（不累计） | 同上 |

条带失败：`StripFailurePolicy` 首次 `RetryOnce`、再次或设备丢失 `FallbackWholeWindow`；
条带失败不计入 `DrawFailureTracker`，由 `ILayerHost::StripRetryWaitMs/RecoverStrip` 独立退避。

重建范围由注入 `RenderBackend` 的 spy 计数断言：表面失败只 `ReleaseSurface`，目标失败只
`ReleaseTarget`，内容失败零释放，整窗回退不触发整设备重建。

## 5. 能力清单

| 能力 | IDComposition | WUC | 判据 | 用例名 |
| --- | --- | --- | --- | --- |
| 目标/表面创建 | `EnsureTarget/EnsureSurface` | `CompositorSurface` | `RenderBackend::Ensure*` 返回值 | 静态审计（无 GUI 验证约束） |
| 一帧一次绘制 | `Painter::BeginFrame/EndFrame` | 同左 | `FrameDriver::rendering_` | `TestFrameDriver` |
| 内容缩放呈现 | `visual_->SetTransform` | `SyncLayout + SetContentScale` | `Present(content_scale)` | 静态审计 |
| 条带层 | `layers()==nullptr` | `CompositorLayerHost` | `SupportsCompositionLayers` | 静态审计 |
| 表面容量 | `SurfaceBroker::Resolve` | 同左 | 复用/重建/拒绝单值 | `TestSurfaceBroker` |
| 单次 Commit | `Present` 内唯一 Commit | 合成器统一提交 | 代码路径唯一 | 静态审计 |
| 失败域 | `DrawFailurePolicy` | 同左 | 纯函数穷举 | `TestDrawFailurePolicy` |

## 6. G2a 转换表用例映射

| 转换表行 | 用例 |
| --- | --- |
| Hidden Show(Reveal/Slide)/ShowNow/Hide/HideNow/QuitBegin | `TestRevealEntrance`、`TestSlideEntranceAndMarkShown`、`TestShowNowAndHideNow`、`TestHiddenEvents` |
| Entering Show 同/异 Motion、ShowNow、Resume、完成边沿、Hide/HideNow | `TestEnteringRepeatShow`、`TestMotionSwitch`、`TestRevealExitCompletion`、`TestSlideExitCompletion` |
| Shown Show/ShowNow/Resume/Hide/HideNow | `TestShownTransitions`、`TestShowNowAndHideNow` |
| Leaving Show/ShowNow/Hide/HideNow/QuitBegin/完成边沿 | `TestLeavingReopen`、`TestRevealExitCompletion`、`TestSlideExitCompletion` |
| Suppress / DpiChanged / DisplayChanged / HoldOffset / Destroy | `TestSuppress`、`TestMiscEvents` |
| 可交互资格与 presence 映射 | `TestRevealEntrance`、`TestSlideEntranceAndMarkShown`、`TestRevealExitCompletion` |
| 滑动退场在运动归零后仍按滑动 | `TestSlideLeavingWithoutMotion` |
| 旧 Hide 不结算 | `TestHideSilent` |

单次入场等价断言：`TestRevealEntrance` 按旧实现的 `EaseOutCubic`、`ClampUnit(unit/0.62)` 与
`kRevealOutSeconds` 公式逐点断言进度与不透明度；重复 Show 按 7.1-1 用 `TestEnteringRepeatShow`
覆盖，不作旧路径等价要求。

## 7. A13 红牌自查（阶段 2）

| 编号 | 结论 | 证据 |
| --- | --- | --- |
| R1 | 通过 | 本阶段未改线程写盘路径；`presence_controller` 无 IO |
| R2 | 通过 | 新增代码无 `[this]` 分离线程捕获；FrameDriver 只在界面线程 |
| R3 | 通过 | 无新增 join；FrameClock 订阅为 RAII |
| R4-R8 | 不适用/保持 | 存储与预览逻辑本阶段未改（R8 属 T3.6） |
| R9 | 通过 | `DrawFailurePolicy` 按域升级，`TestDrawFailureScope` 断言范围 |
| R10 | 通过 | 第 3 节直调点清单；绘制内不调 `SetWindowPos`（仅帧末 `ApplyPendingBounds`） |
| R11 | 通过 | Overlay/Preview 走三轴模型；旧 API 仅为转发壳 |
| R12 | 不适用 | 延迟命令未在本阶段引入 |
| R13 | 通过 | 事件守卫先于状态改写（`presence_controller.cpp` 各分支） |
| R14 | 通过 | 新增 friend 0；无协作者互调 |
| R15 | 通过 | 新增缓存均有容量：`ResourceCache` 128 / 各桶沿用 256/64/32 |
| R16 | 通过 | `theme.h` 不再声明布局常量；`check-metrics.ps1` OK |
| R17 | 不适用 | 本阶段无用户动作写入路径 |
| R18 | 通过 | 期望值来自契约公式与独立字段数（32），非复刻实现 |
| R19 | 通过 | 契约语句均有类型/断言/用例引用（第 6 节） |
| R20 | 通过 | 门禁与负例未改动，真实扫描照常执行 |
| R21-R22 | 不适用 | 未改发布脚本与警告级别 |
| R23 | 通过 | 未改任何界面观感、交互语义与产品决策 |
| R24 | 通过 | 无偏差登记用于红牌 |

## 8. 回归结果（阶段 2 门禁）

| 判据 | 结果 |
| --- | --- |
| A1 全量重建零警告 | clean 构建退出码 0；`warning C` 与 `warning LNK` 计数均为 0 |
| A2 测试 | `checks=2759 failures=0`；基线由 2143 提升至 2759 |
| A3/A4 门禁 | 真实扫描 239 文件通过（下限 220）；ctest 9/9（含七类负例） |
| A11 公开面 | `-Phase 2` 检查通过；基线 1377 / 当前 1648，非白名单差异 0 |
| G2a | 转换表全函数、完成边沿、单次入场等价、重复 Show 登记、A9/A10 用例齐备（第 2/4/6 节） |
| 度量守护 | `check-metrics.ps1` 通过（白名单 16 个历史文件，其余文件禁止布局常量） |
| 评审 | code-review-report 工作区报告：134 文件、0 项未解决发现 |

实现期自查修正（评审前已修，均有用例或路径证据）：纯淡入浮层退场不再收缩几何；
动画退场完成帧不会丢失 `OnRevealEnded` 结算；WUC 路径记录设备代际，使失败域策略生效。

## 9. 未验证项（如实记录）
- 无 GUI 运行约束：DComp/WUC 两条后端的视觉一致性、`Present` 提交时机、条带层实际滚动
  只能由静态路径审计与既有阶段 1 设备恢复逻辑保证，未经实机验证。
- `BeginSubsurfaceFrame/EndSubsurfaceFrame` 已提供并断言前置条件，条带绘制迁移到该入口在
  阶段 3（T3.x）随条带契约统一进行；当前条带仍使用 `CompositorSurface` 的专用入口。
- `HoverId` 强类型已定义并测试，岛内调用点替换属于阶段 3（T3.2/T3.4）。
