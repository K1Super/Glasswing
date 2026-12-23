# 阶段 3 审计记录：Island / Dock 状态切分

> 日期：2026-12-24 · 基线：docs/top-tier-production-plan.md v1.6 · 验证约束：不运行 GUI，只依赖构建、单测、静态审计与门禁脚本

## 1. 任务结论

| 任务 | 结论 | 主要证据 |
| --- | --- | --- |
| T3.0 port 定义与注入 + 计时器外移 | 完成 | `ui/island/island_host.h`、`ui/taskbar/dock/dock_view_port.h`、`window_timers.h`/`island_timers.h`/`dock_timers.h`；布局类 Dip 常量迁入 `ui/core/metrics/layout_metrics.h`；公开面白名单 |
| T3.1 十域状态 + 注入 + ResetTransient + friend 清零 + 阻塞标注 | 完成 | `ui/island/island_state.{h,cpp}`；`island_collaborator.h`；friend 计数 0；`Test*Reset`/`TestDeferredQueueRules` |
| T3.2 提示退场相位、播放键几何、可见性同源、Dismiss 守卫 | 完成 | `SignalExitStartFrame`；`IslandHitInput::metrics`；`ResolveIslandInteractive`；`TestSignalExitStartsFromCurrentFrame`/`TestHitUsesCurrentMetrics`/`TestVisibilitySingleSource` |
| T3.3 PointerWatch 常驻 + 无 this + 预算内退出 | 完成（阶段 1 已实现主体，本阶段补验收） | `TestPointerWatchArmingBudget`：重复布防只切换会话，析构 500ms 预算内退出 |
| T3.4 Dock 命令队列 + OverlayArbiter + 视图状态注入 + friend 清零 | 完成 | `ui/taskbar/dock/dock_state.{h,cpp}`；`DockCommandQueue`；`ResolveDockOverlay`；friend 计数 0；`TestCommandQueue`/`TestOverlayArbiter`/`TestGesturePreservedAcrossModelChange` |
| T3.5 模型分层 diff + 稳定键输入 | 完成 | `ClassifyDockModelChange`；`TestModelChangeLayering`；手势按稳定键重映射（既有逻辑 + 新断言） |
| T3.6 预览会话 + 非注册尺寸源 + 下标重映射 + 换页测量 + 宿主释放 | 完成 | `PreviewThumbnailLayer::KnownSize`；`Present` 首帧要求真实尺寸；换页已在 `OnMouseWheel` 测量；`TestPreviewFirstFrameRatio`/`TestPreviewIndexRemap` |
| T3.7 cloak 统一谓词 + 溢出窗口规则 + 表面容量按需 | 完成 | `platform/desktop/window_state.{h,cpp}`；`TopLevelWindowForOverflowXamlIsland` 纳入壳层类过滤；`DesiredSurfaceCapacity` 按 from/target 包络；`check-metrics.ps1` 通过 |
| T3.8 App HostServices 窄接口 + App friend 清零 | 完成 | `app/host_services.h`；8 个模块改注入；双向 friend 计数 0 |
| T3.9 删除阶段 2 转发壳与旧 API + 全量 A9 | 完成 | `CompositedWindow::Show(ShowRequest)/Exit(ExitSpec)`；旧枚举与 `Reveal*/Slide*/MarkShown` 全部删除；Island/Dock 帧类别纳入 `ShouldContinueFrame` |

## 2. 端口清单

### IslandHost（`ui/island/island_host.h`，IslandWindow 私有继承）

方案 D3.2 列出的 13 项全部存在（`presence` 以 `presence_state` 命名，原因见偏差 1）：
`interactive`、`presence_state`、`RequestFrames`、`StopFrames`、`Invalidate`、`ApplyGeometry`、`ShowFromHost`、`HideFromHost`、`SetDpiScale`、`NotifyHidden`、`OpenPathAsync`、`CopyEntry`、`RequestThumbnail`。

必要补充（协作者实际绘制/命中/布局所需，均为私有继承，不进入公开面）：
`SlideInFromHost`、`ShowNow`、`HideNow`、`ResetTransient`、`effective_dpi`、`monitor_dpi`、`SetMonitorDpi`、`window_handle`、`window_rect`、`ApplyGlassFrame`、`ApplyThemeTokens`、`ResetMouseTracking`、`CancelDeviceRetry`、`graphics_generation`、`graphics`、`compositor_surface`。

### DockViewPort（`ui/taskbar/dock/dock_view_port.h`，DockWindow 私有继承）

`pointer_state`、`hovered_brand`、`pressed_key`、`dragging`、`drag_key`、`RequestFrames`、`StopFrames`、`Invalidate`、`ApplyGeometry`、`ShowFromHost`、`HideFromHost`、`OpenPathAsync`、`window_rect`、`window_handle`、`effective_dpi`、`dpi_scale`、`max_width_dip`、`app_at`、`find_model_index_by_key`、`pinned_index_of`、`icon_screen_rect`、`apply_foreground_active`、`refresh_hover_from_cursor`、`send_to_desktop_layer`。

### AppHostServices（`app/host_services.h`）

平台服务指针（preferences/screenshots/clipboard/icons/catalog/media/environment/file_status/dock/island/menu/tooltip）、运行期标志指针（exiting/shutting_down/startup_phase/system_shutdown）与窄动作回调（外观、退出、任务栏重建、托盘菜单、守卫查询、场景编排、偏好保存、图标预热等）。

## 3. 状态域与写者

| 文件 | 域 | 写者 |
| --- | --- | --- |
| island_state.h | Presentation | IslandStateMachine；`metrics` 由 IslandGeometry 计算后写入 |
| island_state.h | Gesture | IslandInput |
| island_state.h | Signal | IslandSignalPresenter |
| island_state.h | Feedback | IslandFeedback |
| island_state.h | Content | IslandContentController（滚动被输入拖动时由 IslandInput 协作写入） |
| island_state.h | Drop | IslandDropController |
| island_state.h | CloseSession | IslandClickAwayMonitor |
| island_state.h | MenuSession | IslandMenuController |
| island_state.h | Appearance | IslandContentController |
| island_state.h | Marquee | IslandMarquee |
| island_state.h | Media | IslandContentController |
| dock_state.h | Model / Layout / Interaction / Appearance / Session | DockWindow 编排；Layout 动画由 DockAnimator 推进；Interaction 由 DockInputController；会话由各控制器 |

复位：`ResetKind{Compact, Modal, Hidden}`，各域 `Reset(kind)` 只清自己的字段；跨域媒体封面吸附由 `IslandWindow::ResetTransient` 补齐。

延迟命令：`DeferredQueue` 单一队列替代 6 个延迟布尔；入队规则与结算优先级（硬隐藏 > 退出/普通隐藏 > 抑制隐藏 > 恢复）与改造前行为一致，由 `TestDeferredQueueRules` 覆盖。

## 4. A9 帧循环清单

| 入口 | FrameScene 构造点 | 类别 | 用例 |
| --- | --- | --- | --- |
| `CompositedWindow::AdvanceFrame` | composited_window_animation.cpp | Menu/Tooltip/Preview/Island/Dock/Generic | `TestShouldContinueFrame` 穷举 256 组合 + 六类别共享判定 |
| 帧定时器/`kFrameTick` | 同上（`frames_running_` 唯一驱动） | 同上 | 同上 |

## 5. A11 公开面

- 发现并修正基线解析器缺陷：`class X;` 前置声明被当作类定义，导致该头文件后续声明全部落入私有区而漏记。
- 以 HEAD 源码（治理前）重新生成基线：2147 条记录；当前 2957 条。
- 阶段 1-3 的既有变更按文件登记在 `docs/public-surface-whitelist.txt`（新增头使用 `file:` 条目，既有头按文件对账）；`-Phase 3` 检查通过。
- 旧呈现 API 删除项：`Presence` 枚举、`presence()`、`MarkShown`、`RevealIn`、`RevealFadeIn`、`RevealOut`、`RevealOutNow`、`SlideIn`、`SlideOut` 均已从 `CompositedWindow` 删除；新增 `Show(ShowRequest)` 与 `Exit(ExitSpec)`。

## 6. 新增/调整用例映射

| 用例 | 对应条款 |
| --- | --- |
| `TestDeferredQueueRules` | D3.3 延迟命令 / R12 |
| `TestPresentationReset` / `TestGestureReset` / `TestSignalAndFeedbackReset` / `TestContentDropMediaReset` | T3.1 ResetTransient 变体 |
| `TestSignalExitStartsFromCurrentFrame` | G23 提示退场相位 |
| `TestHitUsesCurrentMetrics` | G24 播放键几何 |
| `TestVisibilitySingleSource` | G25 可见性同源 |
| `TestPointerWatchArmingBudget` | T3.3 布防计数 + 预算 |
| `TestCommandQueue` / `TestOverlayArbiter` / `TestGesturePreservedAcrossModelChange` | T3.4 命令队列、浮层互斥、手势栈 |
| `TestModelChangeLayering` | T3.5 / G32 模型分层 diff |
| `TestPreviewFirstFrameRatio` / `TestPreviewIndexRemap` | T3.6 首帧比例、下标映射 |
| `TestShouldContinueFrame`（扩展 Island/Dock） | A9 全量回收 |

## 7. 阻塞调用标注（G45）

- 剪贴板/截图复制与删除：在 `island_content_controller.cpp` 调用点标注“只投递后台任务/索引写盘由 IndexWriter 异步完成”。
- OLE 拖出 `DoDragDrop`：保留既有“模态阻塞、只登记延迟命令”标注。
- 打开/定位路径：`IslandHost::OpenPathAsync` 走平台异步投递，界面线程不等待。

## 8. 红牌自查（R1-R24）

| 项 | 结论 |
| --- | --- |
| R1 JoinFor 忽略后写盘/投递 | 未新增；分离路径仍只读 |
| R2 分离线程裸 this/HWND | 未新增；PointerWatch/WorkerThread 维持共享状态 |
| R3 UI 线程无界 join | 未新增（PointerWatch 300ms、WorkerThread 预算） |
| R4 默认覆盖 Unreadable | 未触及存储加载 |
| R5 索引不可读/空回收 | 未触及回收路径 |
| R6 完整负载常驻 | 未新增 |
| R7 无预算解码 | 未新增 |
| R8 兜底尺寸进入首帧 | 预览 `Present` 要求真实尺寸，否则回退提示 |
| R9 单失败全设备重建 | 未触及 |
| R10 绘制内 SetWindowPos/Refresh | 未新增 |
| R11 手工 MarkShown/第二套呈现状态 | 已删除 `MarkShown` 与旧枚举；三轴唯一 |
| R12 多布尔延迟边沿 | 岛内改为 `DeferredQueue` |
| R13 先写状态后判守卫 | `ShowIsland`/`Dismiss` 守卫前置 |
| R14 新增 friend 或协作者互调 | 新增 friend 0；island/dock/app friend 全部为 0；跨域经注入窄接口 |
| R15 新增无界缓存/表 | 未新增 |
| R16 theme.h 新增布局常量 | 未新增 |
| R17 静默丢弃用户动作 | 未改变结果通道 |
| R18 恒真断言 | 新用例断言独立来源（队列/谓词/比例/映射） |
| R19 注释当契约 | 新契约均落到类型或断言 |
| R20 门禁仅配置期/负例 | 真实扫描 255 文件；ctest 含负例 |
| R21 发布不清理/不校验 | 未触及发布脚本 |
| R22 放宽警告/跳过测试 | 未新增；全量构建零警告 |
| R23 产品约束冲突 | 未新增功能或 UI 面 |
| R24 偏差用于红牌 | 偏差仅用于命名与端口补充（非红牌） |

## 9. 偏差登记

| 条款 | 偏差 | 原因 | 替代验收 |
| --- | --- | --- | --- |
| D3.2 port 方法名 | `presence()` → `presence_state()` | 与 `CompositedWindow` 阶段 2 转发壳重名；旧 API 已删但基类仍有 `presence_axes_state` 读取源 | 端口清单逐项核对 + 公开面白名单 |
| D3.2 port 清单 | 在 13 项之外补充宿主几何/DPI/外观/图形设备方法 | 协作者实际绘制、命中与布局必需；全部为私有继承 | 端口清单逐项核对；公开面 diff 为 0（新方法不计入公开面） |
| D3.2 协作者边界 | 跨域动作经协调者注入的 `IslandPeers`/`DockPeers`/`AppHostServices` 窄接口，不直接持有窗口指针 | 避免 100+ 自由函数对象；保持类型安全与可测 | friend 计数 0；`TestGesturePreservedAcrossModelChange`；静态扫描无窗口指针 |
| D3.2 状态写者 | `PresentationState::metrics` 由 IslandGeometry 写入 | 布局计算与度量生成同源，避免跨域复制 | 状态域复位测试；几何用例 |
| A11 基线 | 修正解析器后以 HEAD 重新生成基线，并按文件对账 | 原基线漏记多数头文件声明，无法作为有效对照 | `-Phase 3` 检查通过；修正记录见本节 |

## 10. 未能验证的部分

- 未做 GUI/实机运行：动画观感、DWM 缩略图首帧比例、真实窗口 cloak 行为均未在桌面会话中观察。
- 溢出窗口类名基于已知系统类名 `TopLevelWindowForOverflowXamlIsland` 静态加入；未在实机枚举确认所有系统版本的溢出宿主类。
- 预览 `Present` 在真实测量失败时回退提示的行为未在实机触发验证，仅由静态路径与比例用例覆盖。
