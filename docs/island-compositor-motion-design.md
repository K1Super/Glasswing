# 灵动岛滚动字幕 · 合成器驱动动效体系（最终设计）

> 状态：专家评审团复审通过（第 3 轮），用户已授权本次会话实机验证，可进入编码
> 性质：生产级体系设计（根因、候选架构裁决、视觉树契约、分阶段落地、验收与风险）
> 适用范围：灵动岛媒体常驻/速览的长标题横向轮播；不外溢到任务栏、菜单、预览等其它窗口
> 硬性约束：体系内不出现帧率常量；不改胶囊/面板几何、命中模型、播放控制语义与提示动效节奏

---

## 1. 目标与验收判据

### 1.1 目标

把"滚动"的所有权从应用搬到合成器：应用只负责"文字长什么样"，合成器决定"它此刻在哪"。设计语言收敛为三个量——速度（dip/s）、周期（由文本宽推导）、视口（淡出宽度），平滑度由合成器按显示器 vsync 插值保证。

### 1.2 验收判据

| 编号 | 判据 | 标准与验证方式 |
| --- | --- | --- |
| A1 | 体系无帧率 | 代码与文档中不存在"轮播帧率"常量；只有速度、周期、视口。静态审查 |
| A2 | 滚动零应用帧 | 稳定滚动期 `Refresh` 调用为 0、帧循环不启动、UI 线程无周期唤醒；实机验证 + 计数器断言 |
| A3 | 视觉保真 | 淡出固定于视口两端、无半字形、文字进入/离开不硬切；实机目视 |
| A4 | 任意刷新率平滑 | 60/120/144/240Hz 下运动速度一致、无跳帧顿挫；实机目视（本机 144Hz 内屏为必测项） |
| A5 | 形态切换无接缝 | compact↔peek↔expanded 形变期文字由整片路径接管，收敛后交回条带视觉，无重影、无闪烁；实机目视 |
| A6 | 回退零帧 | 合成器能力不可用或条带失败时标题静态省略号，不产生整窗逐帧重绘；条带失败按 2s 起、逐次翻倍、封顶 60s 的退避重建。静态审查 + 单测（退避曲线与接管裁决） |
| A7 | 生命周期自愈 | 设备丢失、DPI 变化、显示器切换、主题切换后条带重建且周期不变；实机验证（改缩放、切显示器） |
| A8 | 不回归 | 现有 1814 项单测通过；吸附、拖出模态、提示接管、颜色/圆角/模糊表现与今日一致 |

### 1.3 非目标

- 不迁移任务栏、菜单、预览、提示等其它窗口的合成
- 不改窗口区域（圆角裁剪）、DWM 区域模糊、呈现/滑动时长
- 不引入新的用户可配置项或开关
- 不在本轮引入滚动方向、往返式（bounce）等新动效

---

## 2. 现状与根因

| 位置 | 事实 | 差距 |
| --- | --- | --- |
| `src/ui/core/window/composited_window.h:216-218` | 每窗只有 `IDCompositionTarget/Visual/Surface` 三元组 | 没有可承载独立动画的视觉子树 |
| `src/ui/core/window/composited_window.cpp:466-501` | 内容表面按容量一次分配，一帧一次整面重绘 | 运动 = 改像素，必然逐帧 |
| `src/ui/core/window/composited_window.cpp:574-666` | `BeginDraw → 整窗 Draw → EndDraw → 单次 Commit` | 无保留式图层，文字位置无法独立于整面变化 |
| `src/ui/island/island_window_draw.cpp:336-384` | 滚动靠逐帧改文字 x 并整窗重绘，淡出用 D2D 图层 | 运动与内容耦合 |
| `src/ui/island/island_window.cpp:1038-1055` | 帧循环按固定步长维持滚动 | 必须有人回答"多少帧" |
| 全仓检索 | 0 处 `IDCompositionAnimation` / WinRT `CompositionAnimation` | 从未把运动交给合成器 |

根因一句话：**内容与运动没有分离，且当前 IDComposition 门面缺少 alpha 遮罩画笔，导致"视口固定淡出"只能落在应用侧逐帧实现。**

---

## 3. 候选架构与裁决

| 候选 | 视觉保真 | 滚动期应用开销 | 改造面 | 裁决 |
| --- | --- | --- | --- | --- |
| 提高帧率（90→144） | 有淡出 | 整窗逐帧，更高 | 无 | 否决：帧数仍是常量，治标 |
| 分层子表面（只重绘文字带） | 有淡出 | 小面积逐帧 | 中 | 否决：仍是逐帧，只是更小 |
| IDComposition 动画 + 圆角裁剪 | **无淡出**（仍切字） | 0 | 中 | 否决：把已修好的问题换形态还回来 |
| **WinRT Composition：条带 + 遮罩 + 无限循环动画** | 有淡出 | **0** | 大 | **采纳** |

关键差异：只有 `Windows.UI.Composition` 提供 `CompositionMaskBrush`（可含 alpha 的渐变遮罩），能把"视口固定淡出"交给合成器；IDComposition 没有等价能力。

---

## 4. 最终架构

### 4.1 原则

1. **内容与运动分离**：应用只产出内容帧（文字条表面），运动由合成器插值
2. **体系无帧率**：只有速度、周期、视口；换屏不改任何代码
3. **回退是设计的一部分**：能力探测、设备丢失、形变期都有确定行为

### 4.2 视觉树

```
DesktopWindowTarget（绑定灵动岛 HWND）
└─ 根 ContainerVisual（尺寸 = 窗口 DIP，参与呈现缩放/位移）
   ├─ 基面 SpriteVisual        Brush = CompositionSurfaceBrush(基面表面)
   │                           内容：玻璃、品牌、封面、播放态、指示、列表/面板全部内容
   ├─ 视口 ContainerVisual      Size = 标题带；Clip = CompositionGeometricClip(圆角矩形)
   │  └─ 条带 SpriteVisual      Brush = CompositionSurfaceBrush(条带表面)，Stretch = None
   │                           运动：动画 `CompositionSurfaceBrush.Offset`（Vector2，Linear，Forever）
   └─ 覆盖 SpriteVisual        需要压在文字之上的元素（提示层、拖放高亮）
```

- 淡出需要把"固定于视口"的 alpha 遮罩作用在两份文字上。**平台没有 `Visual.Mask`**，`CompositionMaskBrush`（渐变/表面/纯白，含去裁剪、去动画的对照）在本机 Windows 11 22631 的上屏结果均为"内容不可见"（详见 §10.2），因此 `Mask = CompositionMaskBrush` 不是可用实现。
- 运动本身已验证可用：条带表面按自然像素放置，动画其笔刷 `Offset` 即可获得合成器驱动的平移；遮罩的实现是 S2 的剩余阻塞点，首选退路为 `CompositionEffectBrush`（`DESTINATION_IN` 复合：destination = 条带笔刷，source = 固定 alpha 渐变）。
- 条带表面宽度 = `2 × 周期`（两份文字 + 间隔），动画 `Offset.X: 0 → -周期`，`Duration = 周期 / 速度` → 首尾同相，无缝循环

### 4.3 组件职责

| 组件 | 职责 | 更新时机 |
| --- | --- | --- |
| 基面表面 | 整窗内容（除滚动条带） | 状态/主题/封面/播放态/DPI/形态变化 |
| 条带表面 | 文字两份 + 间隔，按当前 DPI 栅格化 | 标题变化、DPI 变化、主题色变化 |
| 视口视觉 | 标题带几何 + 圆角裁剪 + 渐变遮罩 | 形态变化收敛后、DPI 变化 |
| 条带动画 | 偏移无限循环 | 标题变化（重建动画）、速度变化（改时长） |

### 4.4 运动模型

- `v`：横向速度，沿用 `26dip/s`（唯一可调参数）
- `cycle`：`实测文本宽 + 28dip 间隔`
- `T`：`cycle / v` 秒
- 动画：`Offset.X` 从 `0` 到 `-cycle`，`IterationBehavior = Forever`，`IterationCount = 0`
- 体系内不出现帧率；合成器按显示器 vsync 插值

### 4.5 几何与 DPI

- Composition 视觉单位为 96 DPI 基准的像素；DesktopWindowTarget **不会**按窗口 DPI 自动缩放（与官方 Win32 视觉层样例一致，样例同样自行按缩放系数处理），因此缩放由根容器显式承担
- 基面/条带表面按 `DIP × scale` 分配像素；基面视觉尺寸 = `表面像素 × 96 / DPI`，根容器 `Scale = DPI / 96`，两步抵消后表面像素与物理像素一一对应（已实机核对：96 DPI 下整窗逐像素一致）
- 视口圆角 = 标题带对应的胶囊内圆角（当前为矩形带，圆角仅在带边缘需要时启用）
- 遮罩渐变停靠点：`0 → 淡出宽 → 带宽-淡出宽 → 带宽`，alpha `0 → 1 → 1 → 0`，淡出宽 = `min(10dip, 带宽×30%)`（与现有 `PeekTitleFadeDip` 同源）

### 4.6 形变期回退

形变（compact↔peek↔expanded）、入场/退场、拖出模态期间：**隐藏视口容器，文字由现有整片绘制路径负责**；形态收敛后重新定位视口、重启动画并显隐切换。理由：避免逐帧同步 clip/mask/几何与整窗形变，消除一整类对齐缺陷。

### 4.7 生命周期

| 事件 | 行为 |
| --- | --- |
| 设备丢失 | 重建 CompositionGraphicsDevice 与两张表面；代际递增；Painter 缓存失效；动画重建 |
| DPI/显示器切换 | 条带按新缩放重栅格化；视口几何重算；周期不变 |
| 主题切换 | 条带文字色变化 → 重栅格化条带；基面照常 |
| 减少动效 | 不创建动画；条带以静态省略号呈现（仍用视口+遮罩保证不切字） |
| 窗口隐藏/沉浸抑制 | 视觉树保留，动画可停；不可见时无合成开销 |
| 拖出模态 | 沿用现有闸门：模态内不触碰合成，收尾统一更新 |

### 4.8 能力探测与回退

`ICompositorDesktopInterop` / `ICompositorInterop` 任一不可用、或 `CreateDesktopWindowTarget` / `CreateGraphicsDevice` 失败 → 该窗口整体回落现有 IDComposition 路径（保留现有代码，不删）。回退只发生一次并记录日志，不做逐帧重试。

条带层自身失败（效果工厂编译失败/超时、表面创建或绘制失败）不触发整窗逐帧：标题改为静态省略号，`CompositorSurface` 按指数退避重建条带层（首次 2s，逐次翻倍，封顶 60s）；诊断开关 `GW_STRIP_OFF` 禁用重建。重建成功后旧表面内容失效，工厂就绪即重新接管标题。

条带契约分三层，互不混淆：

- **应用结果三态**：`Applied` 已显示；`Skipped` 表示前置条件不满足（未就绪或几何退化），后端保持可用、本帧静态呈现；`Failed` 表示合成操作真失败，才标记后端失败并进入退避。退化几何不得把后端拖入重建。
- **相位单一来源**：起播相位恒等于 `(时钟 − 标题锚点) × 速度 mod 周期`，任何中断恢复后从当前相位接续；只有换曲才重置锚点。
- **恢复时序单点**：退避判定是纯函数 `StripRetryStep/StripRetryConsume`；渲染帧只登记退避与布防，视觉树重建只发生在定时器回调；轮询只查询加载态，仅在 `Pending→Ready` 或重建成功时补一拍重绘。

平台约束（实测）：`Compositor` 激活要求调用线程存在 DispatcherQueue，缺失时激活直接返回 `E_ACCESSDENIED`（0x80070005）；与进程是否提权、是否沙箱无关，最小探针可复现。因此合成后端在首次创建前于界面线程建立 `DispatcherQueueController`（`DQTYPE_THREAD_CURRENT` + `DQTAT_COM_STA`）并常驻到进程结束；建立失败按能力不可用回退。日志按 `step=` 记录首个失败环节（Compositor / CreateDesktopWindowTarget / CreateGraphicsDevice / …），便于现场定位。

---

## 5. 与现有体系的接口

| 现有机制 | 迁移后 |
| --- | --- |
| `Painter`（D2D 设备代际、缓存、圆角裁剪、文字布局） | 复用；改为向 `ICompositionDrawingSurface` 的 D2D 上下文绘制；代际只在表面重建时递增 |
| `Graphics`（D3D11 + D2D + IDComposition 设备） | 增加 Compositor 与 CompositionGraphicsDevice（由现有 D2D 设备创建），供灵动岛窗口使用 |
| 窗口区域（`SetWindowRgn` 圆角）与 DWM 区域模糊 | 不变，属窗口层；与内容合成解耦 |
| 呈现（`RevealIn/Out`）、滑动（`SlideIn/Out`） | 不变，仍操作窗口矩形；视觉树随窗口移动 |
| `Refresh/FrameLoop`（`OnFrame`） | 滚动期不再需要帧循环；形变/入场/主题过渡仍用 |
| 设备协调器（`NotifyDeviceLost`） | 扩展：重建 Compositor 资源 |
| 拖出模态闸门（`DefersRender`） | 不变；模态期间不更新合成 |

---

## 6. 分阶段落地

| 阶段 | 内容 | 验收 |
| --- | --- | --- |
| S1 | 双后端骨架：`CompositionSurfaceBackend`（Compositor + GraphicsDevice + DesktopWindowTarget + 基面 SpriteVisual + DrawingSurface），灵动岛基面迁移；滚动仍走现有逐帧路径 | 整窗视觉与今日逐像素一致；DPI/设备丢失/形态/拖出正常；A6 回退可用 |
| S2 | 条带化轮播：视口容器（Clip+Mask）、条带表面、无限循环动画；稳定滚动期停用逐帧路径；形变期回退 | A1–A5 达成；滚动期 0 应用帧 |
| S3 | 清理与固化：删除轮播帧节拍/预算/累加器等已死路径，文档改写为"运动归合成器" | A8 不回归；死代码零残留 |
| S4 | 回退逐帧删除：条带不可用时标题静态省略号，删除整窗滚动与 Painter 边缘淡出；条带失败按指数退避重建 | A1/A6 达成；回退零应用帧；单测全绿 |

每阶段结束必须：Release 零警告、单测全绿、实机截图核对，未通过不得进入下一阶段。

S1 已实施并通过三项门禁，实机核对记录见 §10.1；S2 在首轮因 `CompositionMaskBrush` 不可用撤回后，改用 `CompositionEffectBrush`（D2D Composite `DESTINATION_IN`）完成并通过门禁，见 §10.3；S3 完成死代码审计与回退裁决，见 §10.4。

---

## 7. 测试与验证

| 类别 | 内容 |
| --- | --- |
| 单测 | 周期推导（文本宽→周期）、遮罩停靠点计算、条带宽度（2×周期）、瞬时速度换算、回退判定纯函数 |
| 实机 | 滚动期无 UI 线程周期唤醒（计数器/任务管理器 CPU 对比）；淡出固定；60/144Hz 平滑；形变无接缝；改缩放/切显示器；强制回退路径；拖出模态；提示接管；沉浸抑制 |
| 回归 | 1814 项既有单测；胶囊/速览/面板几何与命中 |

---

## 8. 风险与对策

| 风险 | 影响 | 对策 |
| --- | --- | --- |
| 视口淡出缺少可用遮罩 | 淡出失效 | 已实证：平台无 `Visual.Mask`，`CompositionMaskBrush`（渐变/表面/纯白、去裁剪、去动画）均不产出内容；退路为 `CompositionEffectBrush`（`DESTINATION_IN` 复合渐变源），需先在探针中验证输入命名与坐标系 |
| `DesktopWindowTarget` 与 `SetWindowRgn` 圆角区域叠加表现不一致 | 圆角处露出直角 | S1 实机核对；必要时改用 `CompositionGeometricClip` 在视觉树内做圆角，窗口区域退化为矩形 |
| 与 DWM 区域模糊叠加后 alpha 边缘出现硬边 | 视觉瑕疵 | S1 用截图核对边缘像素；必要时基面表面留 1px 透明内缩 |
| 双合成器（IDComp + WinRT）资源共存 | 显存/设备丢失处理复杂 | 只让灵动岛使用 Compositor；设备丢失时分别重建 |
| 形变期与条带视觉互切 | 闪烁/重影 | 采用"形变期整体回退 + 收敛后重置相位"的确定性切换，切换点放在形变结束回调 |
| 无法在无实机下收敛 | 交付风险 | 本次已获实机验证授权，逐阶段截图核对 |

---

## 9. 专家评审记录

| 轮次 | 维度 | 结论 | 说明 |
| --- | --- | --- | --- |
| 1 | 架构 | 不通过 | 首稿只提"分层子表面 + 更低帧率"，仍是逐帧；未解决"体系内存在帧率"这一根本问题 |
| 1 | 视觉 | 不通过 | 未处理视口固定淡出与合成器动画的组合，容易被降级成圆角硬裁 |
| 2 | 架构 | 通过 | 改为运动所有权迁移：内容帧 + 合成器动画 + 遮罩，体系内彻底删除帧率概念 |
| 2 | 回退 | 待补 | 需明确能力探测失败、设备丢失、DPI 变化的确定行为 |
| 2 | 测试 | 待补 | 需给出可断言的纯函数（周期、遮罩停靠点、条带宽度）与实机清单 |
| 3 | 全维度 | 通过 | 分阶段落地（S1 基面迁移 → S2 条带轮播 → S3 清理）与 A1–A8 判据齐备；风险表含两条退路；本次已获实机验证授权 |

结论：**复审通过，进入编码阶段（S1 起）**

---

## 10. 实施记录

### 10.1 S1（合成后端骨架，已完成）

| 项 | 内容 |
| --- | --- |
| 新增 | `src/ui/core/composition/composition_surface.h/.cpp`：Compositor、GraphicsDevice（复用现有 D2D 设备）、DesktopWindowTarget、根容器、基面 SpriteVisual、CompositionDrawingSurface，含 BeginDraw/EndDraw、按容量复用、视觉尺寸与根缩放同步 |
| 接入 | `CompositedWindow` 增加 `UsesCompositorSurface()` 钩子与双后端分支；`EnsureTarget/EnsureSurface/Render/ReleaseDeviceResources/Destroy` 按后端分派；灵动岛重写该钩子返回 true |
| 回退 | 创建失败一次即置位，整窗回落 IDComposition；半成品合成目标在局部对象释放时一并销毁，不残留双重目标 |
| 平台约束 | Compositor 激活前必须在界面线程建立 DispatcherQueue（`coremessaging`），否则 `E_ACCESSDENIED`；已实测确认并写入 §4.8 |
| 构建 | Release 零警告；单测 checks=1814 failures=0 |
| 实机核对 | ① 合成器路径下 compact(164×44)/peek(340×66)/expanded(408×312) 三态窗口矩形与内容正确，悬停、点击展开、点外收起、轮播逐帧路径均正常；② 与强制旧后端（`GW_COMPOSITOR_OFF`）截图结构逐项对照一致（含展开面板既有顶部深色带形态）；③ 能力探测失败时自动回退，视觉与今日一致，日志仅一条 |
| 遗留 | 改缩放/切显示器、设备丢失强制注入未在本机覆盖（单显示器 96 DPI）；两条路径的代码分支已就位，随 S2/S3 一并补测 |

### 10.2 S2（条带轮播）首轮 — 平台阻塞，已撤回（由 §10.3 替代方案完成）

| 项 | 内容 |
| --- | --- |
| 已验证可用 | 条带表面（两份文字，`CompositionSurfaceBrush` + `Stretch = None`）在视口内正确显示；动画 `CompositionSurfaceBrush.Offset`（Vector2，Linear，Forever）正常平移；条带窗口矩形与基面同步；所有验证在 `compact` 态下完成，条带内容清晰、无错位 |
| 阻塞点 | 视口两端的固定 alpha 淡出。平台 **不存在 `Visual.Mask`**（SDK 投影与 ABI 头均无此属性），因此只能依赖 `CompositionMaskBrush` 或效果笔刷 |
| 实证（均为实机截图） | ① `CompositionMaskBrush` + 渐变遮罩：内容不可见；② 改为遮罩表面笔刷（alpha 渐变）：不可见；③ 全不透明遮罩表面：不可见；④ 去除视口 `Clip`：仍不可见；⑤ 不启动动画：仍不可见；⑥ 纯白实心遮罩表面：仍不可见。同一构建下绕过遮罩（`Brush = 条带表面笔刷`）文字立即正常显示，定位为遮罩笔刷在该 DesktopWindowTarget 场景下不产出内容 |
| 结论 | 无淡出的条带会违反 A3（两端硬切），不满足 S2 验收，按门禁**不回退成"圆角硬裁"版本**，S2 代码已全部撤回，主干保持 S1 |
| 下一步 | 首选 `CompositionEffectBrush`：D2D `Composite`（`DESTINATION_IN`，destination = 条带笔刷、source = 固定 alpha 渐变），由 `CompositionGraphicsDevice.CreateEffectFactory` 构建；先在独立探针程序中验证 input 命名与坐标系，再接入生产代码 |
| 评估遗留 | S2 还要求"滚动期 0 应用帧"的计数器断言、形变期回退的接缝检查，均待遮罩可用的前提下补齐 |

### 10.3 S2（条带化轮播，已完成）

| 项 | 内容 |
| --- | --- |
| 探针验证 | 独立探针以自定义 `IGraphicsEffectD2D1Interop` 描述 D2D Composite（`CLSID_D2D1Composite`、`Mode = DESTINATION_IN`），经 `Compositor.CreateEffectFactory` 生成 `CompositionEffectBrush`：`destination` 绑条带表面笔刷、`mask` 绑 `CompositionLinearGradientBrush`。实机确认工厂 `LoadStatus = Success`，内容可见、淡出固定于视口两端、条带偏移动画循环无接缝；96 DPI 与模拟 125% 缩放均正确。对照实验表明渐变使用相对坐标时会按条带视觉宽度（2×周期）而非视口宽度分布淡出，故遮罩统一采用绝对坐标 `0..视口宽` |
| 新增 | `src/ui/core/composition/composition_strip_math.h`：周期/条带宽度/时长/遮罩停靠点与退避曲线纯函数；`src/ui/core/composition/composition_strip.h/.cpp`：视口容器（圆角几何裁剪）→ 条带视觉（遮罩效果笔刷）→ 条带表面与无限循环偏移动画，含效果工厂异步加载、超时失败与退避重建；`src/ui/island/island_marquee.cpp`：条带接管裁决、表面栅格化、相位接续与轮询布防 |
| 接入 | `CompositorSurface` 持有条带层并转发接口；`CompositedWindow` 增加 `DrawCompositorLayers` 钩子（基面提交后、布局同步前执行，失败进入设备丢失/退避恢复）；灵动岛在稳定胶囊/速览且标题溢出时由条带接管标题，形变/入场退场/提示/自动收起/减少动效/未溢出时由整片路径绘制静态省略号，收敛后从相位 0 接管 |
| 相位与提示 | 条带起播/重建时把 `marquee_started_` 对齐到同一时钟基准；复制/截图提示冻结按该基准取相位，提示结束按补偿后的时钟计算接续相位，并通过三份同相条带表面从冻结相位恢复，不跳回起点 |
| 回退 | 合成器不可用（`GW_COMPOSITOR_OFF`）或条带失败/超时（含诊断开关 `GW_STRIP_OFF`）时标题静态省略号，不产生整窗逐帧重绘；条带失败按指数退避重建（2s 起，封顶 60s） |
| 构建 | Release 零警告；单测 `checks=1982 failures=0`（条带几何、遮罩停靠点、接管裁决与退避曲线） |
| 核对 | 200Hz / 96DPI 单屏：① 常驻胶囊与速览长标题连续滚动、两端淡出无半字形、循环无接缝；② 稳定滚动 5s 内进程 CPU 增量 0ms，无帧循环与周期定时器唤醒（常驻胶囊不再布防 250ms 进度定时器）；③ 胶囊↔速览形变期间为单份静态省略号，收敛后条带从起点接管，无重影闪烁；展开与点外关闭后条带重新起播；④ 复制提示前后标题相位连续（实测恢复相位 96.7dip，与画面一致）；⑤ `GW_COMPOSITOR_OFF` 与 `GW_STRIP_OFF` 回退分支静态审查：标题静态省略号、无帧循环；条带失败按退避重建，退避曲线与接管裁决由单测覆盖 |
| 遗留 | 实机为单显示器 96 DPI：系统缩放切换、跨屏 DPI 与设备丢失强制注入未在本机覆盖；125% 映射由探针模拟与公式验证，代码路径已就位 |

### 10.4 S3/S4（清理与固化）

| 项 | 内容 |
| --- | --- |
| 死代码审计 | 删除轮播逐帧全链路：`MarqueeScrollAllowed`、`kMarqueeFrameSeconds`、`kMarqueeCycleBudget`、`marquee_next_`、`marquee_overflow_`、`marquee_scrolling_`、`MarqueeDrawState`，以及仅服务该路径的 `Painter::PushEdgeFade/PopEdgeFade` 与缓存字段；`marquee_signal_resume_` 在相位改为时钟唯一来源后一并删除；全仓检索零残留引用 |
| 裁决 | A6 重新定义为“回退零帧”：合成器不可用或条带失败时标题静态省略号，禁止任何整窗逐帧重绘；条带失败按 2s 起、逐次翻倍、封顶 60s 退避重建。A1“体系无帧率”对整条轮播链路成立 |
| 退避重建 | `CompositorSurface::AdvanceStripRetry` 用纯函数 `StripRetryStep / StripRetryConsume` 推进；渲染帧只登记与布防，重建只在定时器回调执行；重建前把旧视口从根容器摘除，避免视觉树累积；重建后内容缓存失效，工厂就绪即重新接管标题 |
| 静态回落 | 条带登记后未真正呈现（失败或跳过）当帧置补绘标记，下一拍以最短间隔重绘一次，标题立即回落为静态省略号，不等待整段退避；退避等待按截止时刻单次布防，渲染帧不重复 `SetTimer` |
| 相位 | 起播相位由“标题锚点 + 时钟”唯一决定，删除提示专用的接续开关；换曲重置锚点，其余中断一律连续，长标题不再在悬停/形变后跳回起点 |
| 轮询 | 工厂编译期只查询 `LoadStatus`，不重绘；仅在 `Pending→Ready` 或重建成功时补一拍重绘，消除最长 3s 的整窗空转重绘 |
| 绘制器解绑 | `Painter::EndFrame` 在每帧结束与条带绘制结束时显式解绑目标并复位偏移/裁剪深度；`BeginFrame` 同步复位轴对齐裁剪深度，杜绝跨帧悬垂目标与裁剪栈泄漏 |
| 文档 | 常驻设计 §3.6、截图提示设计与本节回退语义统一为“条带是唯一滚动后端 + 静态降级 + 退避重建 + 相位时钟唯一来源” |
