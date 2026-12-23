# Glasswing 顶级化生产方案

> 版本：v1.6（定稿 · 专家评审团放行） · 适用：src 全部生产代码、cmake、scripts、installer、README、docs
> 性质：后续所有改动的唯一执行基线。未列入本方案的结构性改动不得进入编码阶段
> 产品约束：不改变对外行为、界面观感、交互语义与既有产品决策；不新增功能与 UI 面
> 验证约束：禁止实机/GUI 运行验证；验收只依赖构建、单元测试、纯函数穷举、故障注入与静态审计
> 裁决优先级：数据安全 > 功能正确性 > 对外契约 > 可维护性 > 性能 > 风格偏好

**v1.4 修订摘要（第三轮终审 17 项阻断闭环）**

| 来源 | 修订 |
| --- | --- |
| 架构终审 | 附录 E 补 Presence 枚举/RevealOut*、单值到期、SlideIn/SlideOut 改阶段 3；port 方法清单；R14 改"新增 0 + 清单归零"；补 App friend 任务；计时器常量含 .cpp；转换表补 QuitBegin/ShowNow/Resume/Hold 事件族；状态域扩至 10 域；ResetTransient 编排归属；迁移期双写禁止；A2 基线入库 |
| 并发终审 | Empty 产出方与 index_ok 恢复条件 + A5(d)；Queue 版本与快照同临界区；Flush 执行者/超时/UI 预算；预算改并行等待；退出同步写迁移条款；DeleteFileW 白名单补行 + 计数判据；pointer_watch 无 this + 预算内退出 |
| 渲染终审 | 阶段 2 保留转发壳、阶段 3 末删除；转换表全函数 + SlideCompleted 发射者；A9 阶段 3 回收点；A10 RenderBackend seam；G22 改帧续驱条件；条带完整签名与失败归属；预览 API 变更登记 + 兜底取消登记；Refresh 93 处；BeginFrame 不复位 clip_depth_ |
| 完整性终审 | 阶段门禁附加判据编号化；7.1 裁决时点；A3 文件数口径；R16 度量脚本；seam 补全；附录 C 验收统一；红牌判定加强；预览尺寸表容量；布局键尺寸维度；文档卫生 |

---

## 0. 术语与总体规则

| 术语 | 定义 |
| --- | --- |
| 协调者 | 持有跨域不变量与生命周期的顶层对象（IslandWindow、DockWindow、App） |
| 状态对象 | 按域聚合、只有对应协作者可写的普通结构体（POD，无窗口依赖） |
| 协作者 | 只持有自己状态对象与窄接口依赖的方法组类，禁止访问其它域状态 |
| port | 协调者暴露给协作者的窄接口（方法清单见 D3.2），是协作者唯一可用的宿主能力 |
| 不变量 | 任何时刻必须成立的断言；违反即 Debug 崩溃、Release 记录 ERROR 并进入安全态 |
| 失败域 | 绘制失败的最小重建单位 |
| 只读终态 | 线程超时被分离后关联对象进入的状态：禁止写盘、禁止投递、禁止触碰外部对象 |
| 写入租约 | IndexWriter 内部对"比较版本 → 写临时文件 → 原子替换 → 更新版本"的独占区间 |
| 红牌 | 出现即拒绝合并的实现方式，见第 5 章；红牌不接受任何偏差登记 |

**总体规则**

1. 本方案只做质量与结构治理，不做产品行为变更；确需变更的项必须进入 7.1 登记并获得产品裁决
2. 每个改动先建新路径，再切调用方，最后删旧路径；禁止原地大重写
3. 阶段结束时公开面 diff 仅允许附录 E 白名单内的变化，超出即阻断
4. 无法用构建、单测、纯函数穷举或静态审计证明的结论，不得写入完成报告
5. 注释与文档只解释原因；契约以类型、断言和测试为准

---

## 1. 目标与验收判据

### 1.1 目标

- 消除全部 P0，且不引入新的 P0
- 消除全部 P1 根因，同类问题不得以另一种形式复发
- 建立可重复执行的架构门禁、测试门禁、发布门禁
- 建立统一的状态所有权、线程生命周期、存储事务、渲染帧调度、错误处理模型

### 1.2 验收判据

| 编号 | 判据 | 验证方式 |
| --- | --- | --- |
| A1 | 发布前全量重建零警告（`warning C` 与 `warning LNK` 均为空）；阶段 1 起新增/重写文件所在目标启用 `/WX`，阶段 4 全量 `/WX` | 全量构建日志 + `/WX` 目标退出码 |
| A2 | `GlasswingTests` 末行 `checks=N failures=0`，N ≥ 基线 2143（2026-12-24 评审修复后实测；阶段 2 为 2759，阶段 1 为 2136，T1.4 为 2122，T1.3 为 2093，T1.2 为 2057，T1.1 为 2037，immersive 测试重构前为 2116，Phase 0 历史值 1850；基线由 T1.8 写入 `docs/test-baseline.txt` 并同步 `structure-governance-baseline.md`）；新增用例数 ≥ 删除用例数；禁止拆分 Check | 运行测试读取末行 + 映射表入库 |
| A3 | `cmake -P cmake/gate_check.cmake -DGW_GATE_ROOT=<仓库>/src` 退出码 0 且扫描文件数 ≥ 220（口径：`.cpp/.h/.hpp/.inl` 全量含 tests，由 gate 扩展名常量决定；Phase 0 的 171 为仅 `.cpp/.h` 生产源，两者口径不同）；注入违规后退出码非 0 且首条错误为该类规则码 | ctest + 负例 |
| A4 | 七类负例（closure/unresolved/rank/dup/unowned/non-root/thread）各自独立用例，脚本自身断言错误条数恰为 1，ctest 以退出码翻转判定；不使用 `PASS_REGULAR_EXPRESSION`；dup/unowned 用合成 spec 并在用例名标注 | ctest |
| A5 | 索引四例：(a) 来源版本倒序被拒（快照与版本同临界区）；(b) `MarkReadOnly` 后 `Queue` 零写盘；(c) 索引 Unreadable 或线程已分离时回收计数 0；(d) 索引 Empty 启动后回收计数 0 且 payload 文件数不变 | 注入式 backend + spy |
| A6 | 停机三例：(a) 假阻塞任务下并行 `JoinFor` 在总预算内返回；(b) 返回后 spy 写入与投递计数均为 0；(c) `~WorkerThread` 只 Abort，不 drain | WorkerThread 单测 |
| A7 | 剪贴板策略两例：(a) 200MB 文本（低于 256MB）→ 接纳入库、内存缓存 ≤64KB、生成 payload、条目 +1；(b) 300MB → 拒绝、条目数不变 | 策略层单测 |
| A8 | 存储只读/占用文件：保存被拒且原文件字节不变；Corrupt 备份失败同样拒绝写 | 临时根单测 |
| A9 | 帧停止条件：每个帧循环有 `ShouldContinueFrame(FrameScene, now) -> bool` 纯函数 + 穷举单测；`FrameScene` 为纯数据（不含 HWND），按窗口类别参数化；阶段 2 判定集合为 Menu/Tooltip/Preview，阶段 3 起全量；静态清单只枚举帧循环入口（`kFrameTick`/帧定时器/`AdvanceFrame`） | 单测 + 脚本清单 |
| A10 | 失败策略：`DrawFailurePolicy(domain, consecutive, generation_match) -> Action` 纯函数穷举；重建范围由注入 `RenderBackend` 的 spy 计数断言 | 单测 |
| A11 | 公开面两组：既有头 public/protected 归一化签名 diff 的非白名单 MISSING/EXTRA 为 0；新增头公开符号集合等于白名单中"引入阶段 ≤ N"的条目集合；撤销阶段 ≤ N 的 MISSING 已消失 | `scripts/public-surface.ps1` + 白名单 |
| A12 | 发布链路：清 dist → 全量配置 → 构建 → ctest → 版本归一化校验 → 打包 → 版本/时间校验 → SHA256 | 脚本自检输出 |
| A13 | 红牌 R1-R24 逐条打勾；命中即不合并；偏差不适用红牌 | 阶段评审记录 |
| A14 | README 用户可观察行为逐条对应代码位置或单测名，无对应即删句 | 对照表 |
| A15 | P0-6：写失败置脏 → 按预算重试 → 退出前 drain；失败计数经结果通道可见 | 临时根单测 |
| A16 | 阶段门禁 = A1 + A2 + A11 + A13 + 该阶段附加判据（见第 4 章 G1a-G4a） | 阶段记录 |

**判据纪律**

- 每条判据只有一种解释；出现歧义先修订本方案
- 帧计数、层栈深度、重建次数等计数类证据只作辅助；主证据必须是纯函数穷举或可注入 spy 的确定性断言
- 内存、时延等非确定量只作记录，不作门禁

---

## 2. 现状问题域映射

### 2.1 P0

| 编号 | 问题 | 位置 | 设计条款 | 任务 | 验收 |
| --- | --- | --- | --- | --- | --- |
| P0-1 | 索引双写者与旧快照覆盖新索引，孤儿回收误删资产 | clipboard_history.cpp:386、screenshot_store.cpp:322/881 | D3.5 | T1.3/T1.5/T1.6 | A5 |
| P0-2 | BackdropProbe 在 UI 线程无界 join | backdrop_probe.cpp:52 | D3.4 | T1.7 | A6 |
| P0-3 | 剪贴板文本全量常驻 | clipboard_internal.h:20、clipboard_history.cpp:600 | D3.6 | T1.6 | A7 |
| P0-4 | 门禁只在配置期执行 | layer_gate.cmake:258、build-installer.ps1:14 | D3.1 | T1.8 | A3/A4 |
| P0-5 | 发布产物无对应性校验 | build-installer.ps1:85 | D3.12 | T1.8 | A12 |
| P0-6 | 固定项写入无回投、无重试、退出丢弃 | persistence.cpp:70、library_service.cpp:229 | D3.5/D3.9 | T1.4 | A8/A15 |

### 2.2 P1

**全局架构**：G1 友元未切边界（D3.2/T3.0/T3.1/T3.4/T3.8）；G2 呈现双状态与副作用早于守卫（D3.3/T2.1/T3.1）；G3 App friend 泄漏（D3.2/T3.8/T4.10）；G4 AsyncJob stop 丢命令与 detach 契约（D3.4/T1.1/T1.2）；G5 双后端契约分叉（D3.7/T2.3）；G6 theme 混装布局常量（D3.8/T2.7）

**platform**：G7 payload 无白名单（D3.5/T1.5/T1.6）；G8 Unreadable 覆盖（D3.5/T1.4）；G9 UI 线程全量拷贝（D3.6/T1.6）；G10 媒体无超时（D3.4/T4.7）；G11 覆盖层 1Hz 枚举（D3.4/T4.8）；G12 截图索引同步重建（D3.4/T1.5）；G13 线程与节流重复（D3.4/T1.1/T1.2）；G14 解码无总预算（D3.6/T1.5）

**ui/core**：G15 Render 无重入（D3.7/T2.2）；G16 同帧双绘（D3.7/T2.2）；G17 画刷/布局每帧未命中（D3.7/T2.4）；G18 表面失败全重建（D3.7/T2.3）；G19 FrameClock 无销毁协同（D3.4/T2.6）；G20 主题回退写回与漏比（D3.8/T2.7）；G21 条带复用窗口 Painter（D3.7/T2.5）；G22 播放期帧续驱缺失（D3.7/T2.6）

**island**：G23 提示退场相位恒零（D3.3/T3.2）；G24 播放键按目标 metrics（D3.10/T3.2）；G25 可见性三源与穿透（D3.3/T3.2）；G26 PointerWatch 每次建线程（D3.4/T3.3）；G27 菜单回调裸 this（D3.4/T4.9）；G28 quitting 可被展示路径复位（D3.3/T3.1）

**taskbar**：G29 回调同步重入（D3.10/T3.4）；G30 测量即注册与兜底尺寸（D3.10/T3.6）；G31 换页未测（D3.10/T3.6）；G32 标题变化整表重建（D3.2/T3.4/T3.5）；G33 cloak 口径不一致（D3.10/T3.7）；G34 溢出窗口未纳入过滤（D3.10/T3.7）；G35 表面按工作区宽度（D3.7/T3.7）

**工程**：G36 关键路径零测试与恒真断言（D3.11/T4.1）；G37 无 /WX（D3.11/T4.2）；G38 日志无轮转与崩溃转储（D3.9/T4.3）；G39 README 漂移（D3.12/T4.4）；G40 夹具与行尾（D3.11/T4.5）；G41 WIC/环境变量/格式反复创建（D3.7/D3.9/T4.6）；G42 无界小表（D3.6/T4.6）；G43 命中魔数与常量重复（D3.8/T3.0/T3.1/T3.4）；G44 注释矛盾（D3.12/T4.6）；G45 同步外壳调用未标注（D3.4/T3.1）

### 2.3 P2

按模式统一处理：缓存淘汰（D3.6/D3.7）、无界表（D3.6）、重复常量（D3.8）、死代码与弱语义（T4.6）、COM 契约（D3.4）、失败伪装成功（D3.9）。

---

## 3. 设计体系

### D3.1 分层与门禁

1. 目标表唯一事实源：`cmake/gate_targets.cmake` 纯数据 `name|dir|rank|deps|allow_files`；`CMakeLists.txt` 与 `gate_check.cmake` 共同 include；`gw_add_target` 校验目标名存在。
2. `gate_check.cmake` 只接受 `-DGW_GATE_ROOT`，不内置目标表；扩展名常量为 `.cpp/.h/.hpp/.inl`。
3. include 解析覆盖引号与尖括号；`#include <ui/...>` 经包含路径绕行同样按根相对解析。
4. 注册 `gw_gate_real`（真实 `src`，退出码判定，文件数 ≥ 218）与七类独立负例（合成 spec + 临时目录，错误条数恰为 1、规则码精确匹配）。
5. 配置期保留快速检查；发布必须全量配置。
6. 静态审计补"手写 extern 绕过 include 校验"检查。
7. 原始线程创建规则：`std::thread|CreateThread|_beginthreadex` 仅允许 `platform/runtime/worker_thread.cpp` 与 `ui/core/motion/frame_clock.cpp`，其余文件由门禁拒绝（T1.2）。
8. 裸 `DeleteFileW` 受控目录：`platform/clipboard` 与 `platform/capture` 只允许按文件登记的写失败/捕获失败回滚数量，超出即拒绝；其余删除一律经 `store::SafeDelete`（T1.5/T1.6）。

### D3.2 状态所有权与边界

**十域划分**

| 状态对象 | 内容 | 唯一写者 |
| --- | --- | --- |
| PresentationState | 三轴（presence/motion/progress/offset）、metrics、形变、入场时间线、hold_offset、`immersive_suppressed`/`quitting` 标志 | IslandStateMachine（`Advance(now)` 推进三轴；FrameDriver 只读判定） |
| GestureState | 按下、悬停意图、滚动、seek、拼写按下快照 | IslandInput |
| SignalState | 提示相位、文案、退场基准、待定槽 | IslandSignalPresenter |
| FeedbackState | toast、复制/移动反馈 | IslandFeedback |
| ContentState | 页签、列表滚动、缩略图请求、requested_icons | IslandContentController |
| DropState | 外部路径、可接受性、目标 | IslandDropController |
| CloseSessionState | 关闭观察会话、按压状态 | IslandClickAwayMonitor |
| MenuSessionState | 菜单会话、gen token | IslandMenuController |
| AppearanceState | kind/tone/preferred_tone/scene/palette | IslandContentController（主题解析） |
| MarqueeState | 标题、测宽、相位、栅格缓存键、轮询状态 | IslandMarquee |
| MediaState | 媒体快照、pending_seek、optimistic、artwork_span | IslandContentController |

**port 方法清单（协作者唯一可用的宿主能力；禁止调用其它方法或基类 protected）**

```cpp
class IslandHost {                 // 由 IslandWindow 实现，构造时注入
public:
    virtual ~IslandHost() = default;
    virtual bool interactive() const = 0;
    virtual PresenceState presence() const = 0;
    virtual void RequestFrames() = 0;          // 等价 StartFrames
    virtual void StopFrames() = 0;
    virtual void Invalidate() = 0;             // 等价 Refresh
    virtual void ApplyGeometry() = 0;
    virtual void ShowFromHost(const ShowRequest&) = 0;
    virtual void HideFromHost(const ExitSpec&) = 0;
    virtual void SetDpiScale(float) = 0;
    virtual void NotifyHidden() = 0;
    virtual void OpenPathAsync(const std::wstring&) = 0;
    virtual void CopyEntry(std::uint64_t id) = 0;
    virtual void RequestThumbnail(std::uint64_t id) = 0;
};
```

- 协调者以私有继承实现 port（`class IslandWindow : public CompositedWindow, private IslandHost`），port 方法不计入公开面；协作者通过构造注入的 `IslandHost&` 访问
- 协作者构造时注入：自己状态对象的引用 + port 引用
- 协调者不新增任何 public/protected 成员供协作者使用；`CompositedWindow` 既有 public 方法仅由协调者调用
- 任务栏同构：`DockViewPort`（hover/press/drag 状态查询 + `RequestFrames/Invalidate/ApplyGeometry/ShowFromHost/HideFromHost/OpenPathAsync`）

**规则**

1. 状态对象在协调者构造时创建，引用注入；禁止每帧复制整个状态对象
2. `friend` 目标为 0；替换路径是"状态注入 + port"，不是"加 public 访问器"
3. 协作者之间禁止互调；跨域动作经协调者注入的窄接口
4. 同一字段只允许一个写入者；迁移期禁止双写（新旧路径只能有一方写，另一方只读对比）
5. 计时器常量统一：`ui/island/island_timers.h`、`ui/taskbar/dock/dock_timers.h`、`ui/core/window/window_timers.h`；`.cpp` 匿名命名空间中的周期常量一并迁入
6. `ResetTransient(ResetKind)` 由协调者编排，各域提供 `Reset(kind)`；保留 Compact/Modal/Hidden 三变体的几何差异（HardHide 后再展示的几何与现状一致）；字段清单由状态对象生成

### D3.3 呈现模型

三轴正交，禁止合并：

```cpp
enum class PresenceState { Hidden, Entering, Shown, Leaving };
enum class MotionKind { None, Reveal, Slide };
struct PresenceAxes {
    PresenceState state;
    MotionKind motion;
    float reveal_progress;   // 仅 Reveal
    float slide_offset;      // 仅 Slide
    float hold_offset;       // 自动收起等长期位移，不改 presence
};
```

**可交互资格（保持现状）**

- Slide 入场：`SlideIn` 后立即可交互（等价现状 `MarkShown`）
- Reveal 入场：`Entering → Shown` 后可交互
- `hold_offset` 不改变可交互资格

**转换表（全函数；未列组合 = 忽略且不改写状态）**

| 当前 | 事件 | payload | 守卫 | 结果 | 副作用 |
| --- | --- | --- | --- | --- | --- |
| Hidden | Show(Reveal) | anchor/scale/duration | hwnd 有效 | Entering | 定位首帧、先绘后显、RequestFrames |
| Hidden | Show(Slide) | hide_offset/duration | hwnd 有效 | Entering（即刻可交互） | 定位隐藏偏移、Show、RequestFrames |
| Hidden | ShowNow | rect | hwnd 有效 | Shown | 直接展示并绘制一次 |
| Hidden | Hide / HideNow | — | — | Hidden | 幂等 |
| Shown/Entering | QuitBegin | — | — | Leaving | 置退出标志、清空队列、禁止 Restore |
| Hidden | QuitBegin | — | — | Hidden | 置退出标志、清空延迟队列 |
| Entering | Show(同 Motion) | 更新目标 | — | Entering | 只更新锚点/矩形；Reveal 不重置进度；Slide 按新 duration 从当前位置重算速度 |
| Entering | Show(异 Motion) | 新 Motion | — | Entering | 切换 motion，进度按比例映射，不跳变 |
| Entering | ShowNow | rect | — | Shown | 立即完成入场并绘制 |
| Entering | Resume | — | — | Entering | 忽略（已可见） |
| Entering | SlideCompleted | — | slide 到目标 | Shown | 收敛位移 |
| Entering | RevealCompleted | — | reveal 完成 | Shown | 标记可交互 |
| Entering | Hide | duration | — | Leaving | 从当前进度反向、重新计时 |
| Entering | HideNow | — | — | Hidden | 停帧、隐藏、OnHidden |
| Shown | Show | 更新目标 | — | Shown | 只跟随锚点/尺寸 |
| Shown | ShowNow | rect | — | Shown | 只重绘 |
| Shown | Resume | — | — | Shown | 忽略 |
| Shown | Hide | duration | — | Leaving | 从当前形态退场 |
| Shown | HideNow | — | — | Hidden | 停帧、隐藏、OnHidden |
| Leaving | Show | 目标 | — | Entering | 从当前进度接续 |
| Leaving | ShowNow | rect | — | Shown | 立即结束退场并展示 |
| Leaving | Hide | duration | — | Leaving | 幂等 |
| Leaving | HideNow | — | — | Hidden | 停帧、隐藏、OnHidden |
| Leaving | QuitBegin | — | — | Leaving | 清空队列，禁止 Restore |
| Leaving | Resume | — | — | Leaving | 忽略 |
| Leaving | SlideCompleted | — | slide 回位 | Hidden | 停帧、隐藏、OnHidden |
| Leaving | RevealCompleted | — | reveal 归零 | Hidden | 停帧、隐藏、OnHidden |
| Shown/Entering | Suppress | time_scale | 非拖出模态 | Leaving | 压缩时长退场 |
| Hidden/Leaving | Suppress | — | 非拖出模态 | 保持 | 幂等，不播动画 |
| 任意 | DpiChanged | dpi | Entering/Leaving 不改有效 DPI | 保持 | 区域重建、按状态决定重绘 |
| 任意 | DisplayChanged | — | — | 保持 | 几何重算、必要时重绘 |
| 任意 | HoldOffset | target/duration | 可见 | 保持 | 只改 hold_offset，启动帧 |
| 任意 | HoldCompleted | — | — | 保持 | hold_offset 收敛 |
| 任意 | Destroy | — | — | Hidden | 停帧、退订、清空队列、OnHidden（不结算） |

**SlideCompleted 与 RevealCompleted 发射者**

- 仅由 `FrameDriver::Step` 在满足完成条件时发射：`slide_offset` 为 0..1 归一化比例（1 对应 hide_offset_px），完成条件为 `|slide_offset - target| < 1e-3`（Entering 目标 0，Leaving 目标 1）；Reveal 为 `unit >= 1`
- HideNow/Destroy/切换 MotionKind 的帧内不发射上述事件

**不变量**

1. `presence != Hidden` ⇔ `IsWindowVisible`；位移与 hold 不参与
2. 退场期命中保持现状 `HTTRANSPARENT`
3. 仅 Hidden→Entering 允许重置 reveal 进度（差异登记 7.1-1）
4. HideNow/Destroy 必须先停帧后隐藏，`OnHidden` 只调用一次

**延迟命令（拖出模态期间）**

```cpp
struct DeferredCommand {
    enum class Kind { HardHide, ExitHide, PlainHide, ImmersionHide, Restore, QuitBegin };
    Kind kind;
    float time_scale{1.0f};
    bool suppressed{false};
    bool theme_apply{false};
};
```

- Restore 只取消此前未结算的隐藏命令，不触发入场
- QuitBegin/HardHide 清空 Restore/ImmersionHide/ExitHide/PlainHide，并拒绝之后入队的 Restore；后到 Restore 只清除其之前的隐藏命令
- 结算顺序：presence → theme → 宿主回调；逐条出队
- 模态内 Destroy：停帧、清空队列、不结算
- 禁止多布尔表达延迟边沿

### D3.4 线程与生命周期

**WorkerThread（共享状态）**

```cpp
struct WorkerToken {
    std::atomic<bool> stop{false};
    std::atomic<bool> detached{false};
    std::atomic<bool> readonly{false};
    std::atomic<bool> aborted{false};
};
class WorkerThread {
public:
    enum class JoinResult { Joined, Detached };
    ~WorkerThread();   // 只 Abort + JoinFor(0)；drain 由宿主停机执行
    bool Start(std::function<void(std::shared_ptr<WorkerToken>)> body);
    void RequestStop();               // 拒绝新任务；已入队任务 drain 到全局截止
    void Abort();
    JoinResult JoinFor(unsigned timeout_ms);
    static void JoinAll(std::span<WorkerThread*> services, unsigned overall_budget_ms);
    std::shared_ptr<WorkerToken> token() const;
};
```

**NotifyTarget（不可拷贝、同锁、generation）**

```cpp
class NotifyTarget {
public:
    NotifyTarget();
    NotifyTarget(const NotifyTarget&) = delete;
    NotifyTarget& operator=(const NotifyTarget&) = delete;
    void Bind(HWND window, unsigned generation);
    void Revoke();                                            // 与 Post 同锁
    bool Post(UINT message, WPARAM wparam, LPARAM lparam, unsigned generation) const;
private:
    struct State;
    std::shared_ptr<State> state_;
};
```

- generation 进程级单调，Bind 分配；Post 与窗口过程双重校验
- 既有消息载荷编码不变；generation 走独立参数
- 禁止闭包捕获裸 `HWND`/`HANDLE`；静态门禁 `std::thread|CreateThread` 仅允许 `worker_thread.cpp` 与 `frame_clock.cpp`

**停机五阶段（并行等待）**

1. `Revoke`：通知目标失效
2. `RequestStop`：拒绝新任务，已入队任务 drain 到全局截止
3. `Flush`：写入窗口关闭后，对全部 `IndexWriter` 并行执行 `Flush(500ms)`；`Abandoned` 必须记录 ERROR、累加 dirty 计数并置 `dirty_on_exit`，下次启动先对账（A15）
4. `JoinFor`：并行等待，单服务 ≤ 300ms，总等待 ≤ 2000ms（`WorkerThread::JoinAll(services, overall_budget_ms)` 统一入口，禁止宿主串行累加）
5. `Detached`：置 `token.detached`，关联对象进入只读终态（`MarkReadOnly`），禁止写盘与投递；线程退出记录 WARN；凡发生 Detached 一律补置 `dirty_on_exit` 兜底

析构只 Abort + JoinFor(0)；drain 仅由宿主停机执行。

**后台线程登记表**

| 线程 | 现状 | 目标 |
| --- | --- | --- |
| AsyncJob（7 服务） | 超时 detach | WorkerThread + drain/abort |
| folder_watch | 裸线程、句柄只置空 | WorkerThread + NotifyTarget |
| pointer_watch | 每次布防新建、无界 join | 常驻 shared-state（不持 this）+ 原子布防 + 预算内退出 |
| shell_environment | 500ms 轮询 + detach | WorkerThread + 事件驱动 |
| immersive_probe | JoinFor 结果被忽略 | WorkerThread + 只读终态 |
| backdrop_probe | 无界 join、成员函数线程 | 采样体与 DXGI 资源移入 shared_ptr<State>，Run 不持 this；有界停机 |
| shortcut 每动作线程 | detach 无回收 | 单串行 AsyncJob |
| frame_clock | 裸 HWND PostMessage | 单例线程 + NotifyTarget + generation + RAII 退订 |

> T1.2 完成核对（逐行）：上表 8 行全部落地——AsyncJob 由 WorkerThread 托管并区分 drain/abort；folder_watch 与截图监听经 WorkerThread；pointer_watch 改为常驻共享状态、布防原子切换、析构预算 300ms；shell_environment/immersive_probe 使用 WorkerThread + NotifyTarget；backdrop_probe 提前完成 State 化与 300ms 有界停机；shortcut 收敛为单串行 AsyncJob；frame_clock 提供 RAII 订阅。静态门禁拒绝 `worker_thread.cpp`/`frame_clock.cpp` 之外的原始线程创建。

**UI 线程纪律**

1. 禁止无界 join、同步跨进程调用、全量文件枚举/解码/写盘
2. 可能阻塞超过 5ms 的调用（文件 IO、跨进程、COM 等待）必须移至工作线程；停机等待、`IndexWriter::Flush`（500ms）与 `Queue` 的租约等待（≤50ms）是显式豁免，须在调用点标注预算
3. OLE 拖拽 `DoDragDrop` 属平台模态循环，显式豁免；模态内只许登记延迟命令
4. 阻塞性调用必须在调用点标注"阻塞/跨进程/可能秒级"与不可迁移原因

**日志器生命周期**

- 不析构单例 + `stopped` 标志；Shutdown 后写入 no-op
- 崩溃转储的最后 200 条日志由写入点的固定环形缓冲提供

### D3.5 存储事务

**可写性闸门**

```cpp
enum class ReadStatus { Missing, Empty, Oversize, Corrupt, Unreadable, Ok };
struct StoreLoad { ReadStatus status; bool writable; bool index_ok; };
```

- 产出方：`LoadStore(root, path)` 统一判定；0 字节 → Empty，解析失败 → Corrupt，超限 → Oversize，读取失败 → Unreadable；`screenshot_store.h` 的私有 `IndexStatus` 一并改为该六态口径
- `Missing` → writable=true，index_ok=false
- `Empty/Oversize` → writable=true，index_ok=false；保存前保留原文件（Empty 复制，Oversize 同目录移动以避开界面线程大文件拷贝）；index_ok=false 期间禁止回收
- `Corrupt` → 备份成功才 writable=true；备份失败 writable=false + ERROR
- `Unreadable` → writable=false；Save 返回 false + ERROR
- `index_ok` 恢复条件：一次成功保存后置 true
- **Empty 闭环**：截图按文件回填；剪贴板无源可读时不重建（历史不可恢复），但绝不删除任何 payload；回收仅在 index_ok=true 且索引非空时执行
- 剪贴板索引曾为 Empty/Oversize/Corrupt 时写入 `preserve_payloads.txt` 保护标记：此后本库不再回收任何既有 payload（T1.6 实现细节）

**IndexWriter（租约 + 版本单调）**

```cpp
class IndexWriter {
public:
    enum class QueueResult { Accepted, RejectedReadOnly, RejectedStale };
    enum class FlushResult { Durable, Abandoned, ReadOnly };
    QueueResult Queue(std::uint64_t source_version, std::vector<std::wstring> lines);
    FlushResult Flush(unsigned timeout_ms);   // 默认 500ms
    void MarkReadOnly();
    std::uint64_t last_written_version() const;
};
```

- 租约：单一 mutex + `try_lock_for(50ms)`；获取失败返回 `Abandoned`，本次不写
- 租约内完成"比较版本 → 写临时文件 → FlushFileBuffers → MoveFileEx → 更新版本"
- 版本与快照必须在同一临界区取得：Store 先取版本再序列化，二者不可分离
- `MarkReadOnly` 与租约同锁；无法立即获取时置 pending 原子标志，当前写完成后生效
- `Flush` 用条件变量等待"队列空且无在途租约"，等待不持租约；超时返回 Abandoned
- 索引写盘只允许经 IndexWriter；退出路径的同步补写改为 `Flush(500ms)`，禁止直接 `SaveIndex`

**删除序与回收**

1. 索引 durable 先于删除
2. 可重建优先回填；只有"无法解析且无法重建"进入 `pending_delete`
3. `pending_delete.txt` 独立原子写；连续 2 次启动未引用且首次发现早于本次启动才删
4. index_ok=false 或只读终态时回收计数为 0

**路径白名单与迁移**

- 新数据只存库内相对文件名；`IsSafeFileName`（共享实现）校验，使用时拼 root_
- 旧绝对路径命中库根前缀则转相对名；否则保留并标 `legacy_path`，禁止删其文件
- 用户数据删除收敛 `SafeDelete(root, name)`；静态门禁禁止 `clipboard/capture` 裸 `DeleteFileW`
- 例外白名单（临时/回滚）：`store_format` 临时文件、`image_decode` 转换失败、`clipboard_image` 捕获失败、`clipboard_history.cpp:549` 写失败回滚；按行登记，白名单外计数必须为 0

**写入原子性**

- 临时文件唯一命名 + FlushFileBuffers + MoveFileEx(REPLACE|WRITE_THROUGH)（保留）
- 失败返回 false，调用方必须处理

### D3.6 负载与内存预算

| 对象 | 预算 | 超限行为 |
| --- | --- | --- |
| 剪贴板内存文本缓存 | 单条 ≤ 64KB，仅预览 | 大文本只存 payload 路径，复制时读盘 |
| 剪贴板单条上限 | 保持 256MB 拒绝语义 | 不改变接纳行为 |
| 图片解码 | ≤ 64M 像素且 ≤ 512MB | 返回 nullptr + WARN |
| 缩略图 | ≤ 320px 边长 | 沿用现有 WIC 缩放 |
| 图标缓存 | 256 项 LRU + 固定项钉住 | 文件图标不得挤出固定项 |
| 文本布局缓存 | 128 项（沿用），键含 usage + 尺寸维度 | 触顶淘汰最旧 1/8 |
| 画刷缓存 | 256 项，精确 float 键（沿用），LRU | 静态色复用；逐帧 alpha 不优化命中率 |
| 圆角几何缓存 | 32 项（沿用） | 收敛帧（IsSettled）整像素键，动画帧精确键 |
| 文件状态表 | 2048 项 LRU + TTL（新增，登记 7.1-7） | 超出淘汰 |
| 图标尝试表 | 512 项 LRU（新增，登记 7.1-7） | 超出淘汰 |
| 预览尺寸表 | 每会话按实际窗口数（不设固定上限），与窗口集合同生命周期 | 会话结束清空 |

- 所有缓存声明容量常量与淘汰策略；禁止无界增长
- 上限常量标注"沿用现状/新增"；新增登记 7.1

### D3.7 渲染与帧调度

**FrameDriver 唯一入口**

```cpp
enum class DrawDirty { Content, Geometry, Theme, Presentation };
class FrameDriver {
public:
    void RequestDraw(DrawDirty dirty);
    bool Step(double now);
private:
    bool rendering_{false};
    std::uint64_t generation_{0};
};
```

1. `Render()` 只允许由 `FrameDriver::Step` 调用；9 个直调点（Show、ApplyRevealBounds、AdvanceFrame、WM_SIZE、WM_DPICHANGED、WM_DISPLAYCHANGE、设备重试定时器、DWM 合成变化、Refresh）全部改为 `RequestDraw`；`Refresh` 现有 93 处调用保留原语义并统一转发
2. 每 surface 每帧一次 Begin/End；子层在基面 EndDraw 后、唯一 Commit 前绘制
3. `DrawDirty::Geometry` 只表示待提交矩形脏：先按新尺寸绘制 → SetWindowPos → 补圆角区域
4. 无帧运行时 `RequestDraw` 立即绘制一次；帧运行中只登记
5. 一帧最多一次整面绘制；`rendering_` 为真时禁止重入

**失败域**

```cpp
enum class DrawFailureDomain { Surface, Target, Device, Content };
enum class DrawAction { Ignore, RebuildSurface, RebuildTarget, RebuildDevice, FallbackBackend };
DrawAction DrawFailurePolicy(DrawFailureDomain, int consecutive, bool generation_match);
```

- 能力探测失败（构造 `CompositorSurface` 失败）：一次性 `compositor_failed_` 永久回退，不重探（沿用）
- 绘制期 Surface 失败：只重建表面；连续 3 次才 FallbackBackend 一次；成功后 consecutive 归零
- `generation_match` 表示失败时的设备代际是否仍为当前代际：不匹配则只忽略本次
- 条带失败不计入 `consecutive`，走独立退避（见 ILayerHost）
- 禁止一个失败触发全设备重建；重建后复位 SyncLayout/SetContentScale

**缓存与布局**

1. 布局键 = `text|style|alignment|paragraph|ellipsis|usage|width|height`；`usage ∈ {Draw, Measure}`；Measure 固定 4096×64
2. 绘制路径 SetLayoutWidth/SetLayoutHeight 成对；Measure 使用独立实例，不被绘制改写
3. 画刷淘汰分桶 + 侵入式 LRU（O(1)），触顶释放最旧 1/8（策略，不作命中率判据）
4. 条带绘制：同一 `Painter::BeginSubsurfaceFrame(ctx, generation)`，前置断言 `clip_depth==0 && axis_clip_depth==0 && generation==当前设备代际`；结束 `EndSubsurfaceFrame()` 只解绑上下文，不清缓存；`BeginFrame` 不再静默复位 `clip_depth_`，帧末由 `EndFrame` 断言全部归零
5. 圆角几何仅收敛帧用整像素键（`IsSettled()`：morph_t==1 且 reveal_progress==1 且无 slide）

**双后端能力**

```cpp
class ILayerHost {
public:
    virtual ~ILayerHost() = default;
    virtual bool EnsureStrip(int width, int height) = 0;
    virtual HRESULT BeginStripDraw(ID2D1DeviceContext** ctx, POINT* offset) = 0;
    virtual HRESULT EndStripDraw() = 0;
    virtual void ApplyStrip(float phase, bool visible) = 0;
    virtual void HideStrip() = 0;
    virtual void FailStrip() = 0;          // 能力失败：整窗回退
    virtual void RecoverStrip() = 0;
    virtual unsigned StripRetryWaitMs() const = 0;
};
class RenderBackend {
public:
    virtual bool EnsureTarget(HWND) = 0;
    virtual bool EnsureSurface(int width, int height) = 0;
    virtual HRESULT BeginDraw(ID2D1DeviceContext** ctx, POINT* offset) = 0;
    virtual HRESULT EndDraw() = 0;
    virtual void Present(float content_scale, unsigned dpi) = 0;
    virtual bool SupportsCompositionLayers() const = 0;
    virtual ILayerHost* layers() = 0;
    virtual DrawFailureDomain last_domain() const = 0;
};
```

- 频段条不是后端层（现状 D2D 绘制），不进入 ILayerHost
- 条带失败归属：`enum class StripFailureAction { Ignore, RetryOnce, FallbackWholeWindow }; StripFailureAction StripFailurePolicy(HRESULT, int consecutive);`
- `EndStripDraw` 失败：设备丢失 → `FallbackWholeWindow`；其余 → `RetryOnce`，再次失败 → `FallbackWholeWindow`
- 条带失败不计入 `DrawFailurePolicy` 的 consecutive
- 圆角窗口区域与 DWM 模糊属窗口层，不进后端
- 表面容量：`DesiredSurfaceCapacity` 只给动画包络，不超工作区宽度
- 能力清单（A10 式）：`能力 | IDComposition | WUC | 判据 | 用例名`，覆盖条带、内容缩放、容量、单次 Commit

**帧循环停止条件**

1. 每个帧循环有 `ShouldContinueFrame(FrameScene, now)` 纯函数 + 穷举；基类单一帧循环按窗口类别参数化 `FrameScene`；阶段 2 判定集合为 Menu/Tooltip/Preview（Menu/Tooltip 无自有帧循环时只校验输入构造），Island/Dock 在阶段 3 纳入
2. 播放态由内容信号续帧 + 沿用现有整窗节拍（基类 `AdvanceFrame`/`StopFrames` 驱动）；不得新增帧率或循环预算
3. 无动画、无内容变化、无未兑现脏标记时立即停帧

### D3.8 主题与布局

1. `theme.h` 只保留语义令牌、调色板、角色与解析函数；布局常量迁至 `ui/core/metrics/*.h`
2. `ThemeTokens` 单一字段遍历源，`SameTokens/MixTokens/Palette` 由它生成
3. `MatteFallback` 只作渲染期投影，不写回 `theme_tokens_`
4. 命中强类型：`enum class HoverKind` + `struct HoverId { HoverKind kind; int index; }`
5. 绘制层禁止新增硬编码颜色
6. 布局常量去重：品牌间距、中心线、指示线、跳动幅度集中 metrics；`ui/core/theme` 外禁止 `constexpr` 布局常量（脚本 `check-metrics.ps1` 校验，白名单例外）

### D3.9 错误处理与可观测性

1. HRESULT 分类 `DeviceLost/Transient/Permanent`
2. 禁止 `catch (...)` 静默返回
3. 用户动作必须有结果通道；本版不新增 UI，失败以 ERROR 日志 + 计数呈现
4. 日志异步队列 + 8MB×5 轮转 + 分级；不析构单例
5. 崩溃：未处理异常过滤器 + `logs\crash-<pid>.dmp` + 环形缓冲 200 条
6. 日志不含剪贴板/文件内容与令牌；路径截断为文件名

### D3.10 交互一致性

**预览会话**

1. 尺寸源：非注册查询 `GetClientRect` + `DWMWA_EXTENDED_FRAME_BOUNDS`；不可用时才用已注册查询
2. 首帧：上次成功尺寸 → 单帧补测 → 仍无则本帧不计入；连续 3 次失败才排除
3. 不计入时维护 `window_index → 卡片下标` 重映射并同步 `scroll_max`；`ComputePreviewLayout` 增加输出映射参数（API 变更登记附录 E）
4. 换页先测量目标页再布局
5. 宿主释放在 `Dismiss`、`OnRevealEnded`、析构三处；禁止挂 `StopFrames`；RAII 按 `occupying()`
6. 取消 1920×1080 兜底（登记 7.1-6）

**浮层仲裁**

```cpp
enum class DockOverlay { None, Preview, Tooltip, Menu };
```

- 任一时刻最多一个主动浮层；Menu 独占；Preview 优先 Tooltip
- `DockOverlay` 字段唯一写者为 `DockWindow::SetOverlay`；Preview/Tooltip/Menu 控制器只通过 port 请求，不直接改写
- 关闭走单一 `SetOverlay(None, reason)`

**输入与关闭**

1. 命中、悬停、拖拽插入点以稳定键表达
2. 指针状态显式：Idle/Hover/Pressed/Dragging
3. 外部点击关闭以按压钩子为主判据（60ms 兜底保持）；前台事件只用于激活指示
4. 模态期间只许登记延迟命令

**回调**

1. 宿主回调改为命令对象或下一拍消息
2. 菜单回调用 `weak_ptr` 令牌；注册在对方销毁前显式解绑
3. 拖入首帧外壳解析若可能阻塞，标注并提供时延上限

### D3.11 测试与门禁

**seam 清单**

| 对象 | seam |
| --- | --- |
| 剪贴板取数 | `IClipboardSource`（默认 Win32 实现） |
| 索引写入 | `IIndexBackend`（临时根 + spy） |
| 存储读取 | `LoadStore` 注入路径与只读标志 |
| 停机/超时 | 时钟与预算参数化 |
| 剪贴板根/截图根 | 构造注入 |
| 窗口目录 | 快照源注入 |
| 渲染后端 | `RenderBackend` 构造注入（默认实现），spy 记录重建与提交 |
| 通知/帧时钟 | `NotifyTarget` 可注入假窗口过程；FrameClock 提供手动推进 tick source |
| 异步索引重建 | `IndexWriter::Flush(timeout)` + spy 计数为唯一同步屏障，禁止 sleep |

**分层**

- L1 纯函数：布局、状态迁移表、原子写入、索引编解码、对比度、失败策略、帧停止谓词
- L2 子系统：ScreenshotStore、ClipboardHistory、Persistence、IndexWriter、WorkerThread、NotifyTarget
- L3 冒烟：`--quit` 无实例返回码、单实例 helper 纯函数；禁止启动可见 UI

**纪律**

1. 新增分支必须有用例；各阶段验收含当阶段用例，不得后补
2. 期望值独立来源：需求常量表 + 出处，或性质断言
3. 定点变异清单（断言名 + 文件:行），保存变异 diff 与失败输出；不使用随机抽样
4. 夹具 GUID 临时目录，与真实用户目录隔离
5. `/W4` + `/WX`；SDK/cppwinrt 头以 SYSTEM 包含
6. 门禁文件数下限与六类负例见 D3.1

### D3.12 发布流水线与文档

**两条路径**

| 路径 | 要求 |
| --- | --- |
| 日常增量 | 可复用缓存，但必须执行 ctest（含真实门禁）；不打包 |
| 发布全量 | 清 dist → `-Clean`/`--fresh` 全量配置 → 构建 → ctest → 版本校验 → 打包 → 版本/时间校验 → SHA256 |

**发布校验**

1. 检测运行实例，存在即中止
2. exe：`FileVersion == <ProjectVersion>.0`、`ProductVersion == <ProjectVersion>`
3. 安装包同规则；Setup 写入时间晚于构建开始
4. 输出 `dist\SHA256.txt` 与发布记录
5. 文件名保持 `Glasswing-Setup.exe`

**文档**

1. README 只保留最终用户内容
2. 行为描述逐条对应代码位置或单测名
3. 注释与实现矛盾视为缺陷

---

## 4. 模块任务

### 阶段 1：基础设施与 P0

| 任务 | 内容 | 依赖 | 验收 |
| --- | --- | --- | --- |
| T1.1 | WorkerThread/WorkerToken/NotifyTarget + 单测 | — | A6 |
| T1.2 | AsyncJob 迁移 + 线程登记表 + frame_clock/pointer_watch 的 NotifyTarget 化 | T1.1 | A6、静态门禁（原始线程限定两文件） |
| T1.3 | IndexWriter（租约/版本/条件变量）+ 单测 | T1.2 | A5 |
| T1.4 | 存储可写性闸门（LoadStore 六态）+ 失败回投 + 脏重试 | T1.2 | A8、A15 |
| T1.5 | ScreenshotStore：异步重建、单一写入、删除序、两阶段回收、白名单、解码预算、退出 Flush | T1.3/T1.4 | A5、A8 |
| T1.6 | ClipboardHistory：负载分层、UI 线程瘦身、序号语义、索引迁移、退出 Flush | T1.3/T1.4 | A7 |
| T1.7 | BackdropProbe：State 化 + DXGI 资源归属 + 有界停机 | T1.1 | A6 |
| T1.8 | gate_targets + gate_check + 真实扫描 + 六类负例 + 发布两路径 + 公开面脚本（双快照 + 白名单 + 基线冻结）+ test-baseline.txt | — | A3/A4/A11/A12 |

**G1a 阶段附加判据**：A3、A4、A12（T1.8 产物）；A5、A6、A7、A8、A15；线程登记表逐行核对；DeleteFileW 白名单外计数 0；公开面基线由 T1.8 冻结且先于 T1.1 完成。

**阶段 1 实现要点（T1.2-T1.7）**

- 线程：AsyncJob 由 WorkerThread 托管（drain/abort/readonly）；原始线程创建由门禁限定在 `worker_thread.cpp` 与 `frame_clock.cpp`；PointerWatch 常驻共享状态、析构 300ms 预算；BackdropProbe 采样体与 DXGI 资源移入 `shared_ptr<State>`。
- 存储：`ReadStatus` 统一为六态；`LoadStore` 负责备份与写权限探测；`IndexWriter` 是索引唯一写入者（版本单调、50ms 租约、500ms Flush）；截图库异步重建并两阶段回收；剪贴板负载改存库内相对名，文本内存缓存封顶 64KB。
- 停机：各服务先并行 RequestStop，再在共享截止时刻内 JoinFor；退出索引一律 `Flush(500ms)`，分离线程进入只读终态。
- 对齐：`screenshot_store` 重建完成前不写索引（`index_base_ready`），避免空索引导致下一次启动误回收存量截图。

### 阶段 2：渲染与窗口基类

| 任务 | 内容 | 验收 |
| --- | --- | --- |
| T2.0 | PresenceController 契约冻结（含 EntranceTimeline 接口，仅设计） | 契约评审 |
| T2.1 | PresenceController 实现 + 旧 API 转发壳（RevealIn/SlideIn/MarkShown/presence 内部委托；阶段 3 末删除） | 转换表单测、单次入场等价断言 |
| T2.2 | FrameDriver 唯一入口 + 重入令牌 + 9 直调点归类（Refresh 93 处统一转发） | A9（已迁移窗口）、直调点清单 |
| T2.3 | DrawFailurePolicy + SurfaceBroker + RenderBackend/ILayerHost（含条带降级） | A10 |
| T2.4 | ResourceCache 分桶 LRU + 布局 usage/尺寸维度 + 画刷精确键 | 缓存一致性单测 |
| T2.5 | Painter EndFrame/BeginSubsurfaceFrame + 层栈断言（BeginFrame 不复位 clip_depth_） | 不平衡断言单测 |
| T2.6 | FrameClock RAII + NotifyTarget + 帧续驱条件 | 生命周期单测 |
| T2.7 | ThemeTokens 遍历源 + metrics 下沉 + HoverId 强类型 + check-metrics 脚本 | 全字段一致性单测 |

**G2a 阶段附加判据**：A9（仅已迁移窗口：Menu/Tooltip/Preview）、A10；转换表全函数单测（含 SlideCompleted/RevealCompleted 发射者）；帧续驱条件单测；转发壳与旧路径在单次入场路径上的等价断言（重复 Show 行为按 7.1-1 登记，以转换表用例覆盖，不作等价要求）。

**阶段 2 实现要点（T2.1-T2.7）**

- 呈现：`PresenceController` 独占三轴与时间推进，旧 `RevealIn/SlideIn/MarkShown/presence()` 全部只做事件翻译；转换表与可交互资格见 `docs/presence-controller-contract.md`。
- 帧：`FrameDriver` 是 `Render()` 唯一入口（重入令牌 + 脏标记合并）；9 处直调点改为 `RequestDraw`；`ShouldContinueFrame` 纯函数按窗口类别参数化。
- 失败域：`DrawFailurePolicy` + `DrawFailureTracker` 按 Surface/Target/Device/Content 升级，`RenderBackend` seam 默认实现托管窗口组合资源，`ILayerHost` 适配合成器条带。
- 缓存：`ResourceCache` 分桶 LRU；文本布局键含 usage/尺寸/对齐/段落/截断；画刷沿用精确位键。
- 层栈：`LayerStack` 成对计数；`BeginFrame` 不复位深度，`EndFrame` 记录不平衡并复位；新增 `BeginSubsurfaceFrame/EndSubsurfaceFrame`。
- 主题：`ThemeTokens` 全字段遍历源驱动比较与混合；布局常量迁至 `ui/core/metrics`，`check-metrics.ps1` 白名单限定历史文件；`HoverId` 强类型定义（岛内替换属阶段 3）。
- 审计记录：`docs/phase2-render-audit.md`（A9/A10/直调点/能力清单/G2a 用例映射/红牌自查）。

### 阶段 3：Island / Dock 状态切分

| 任务 | 内容 | 验收 |
| --- | --- | --- |
| T3.0 | port 定义与注入（IslandHost/DockViewPort）+ 计时器常量外移（含 .cpp 常量）+ 帧接口函数对象 | port 清单核对、公开面白名单 |
| T3.1 | Island 十域状态 + 注入 + ResetTransient 编排 + friend 清零 + 阻塞调用标注（G45） | 状态域单测、friend 计数 0 |
| T3.2 | 提示退场相位、播放键几何、可见性同源、Dismiss 守卫 | 帧序列断言、可见性同源断言 |
| T3.3 | PointerWatch 常驻 + 无 this 捕获 + 预算内退出 + 前台事件补充 | 布防计数 + 预算断言 |
| T3.4 | Dock 命令队列 + OverlayArbiter + 视图状态注入 + friend 清零 | 手势栈不重建断言 |
| T3.5 | 模型分层 diff + 稳定键输入 | diff 用例 |
| T3.6 | 预览会话 + 非注册尺寸源 + 重映射输出 + 换页测量 + 宿主释放 | 首帧比例断言、下标映射断言 |
| T3.7 | cloak 统一谓词 + 溢出窗口规则 + 表面容量按需 | 谓词用例、容量上限断言 |
| T3.8 | App HostServices 窄接口 + App friend 清零 | 公开面白名单、friend 计数 |
| T3.9 | 删除阶段 2 转发壳与旧 API | A11 白名单到期、全量 A9 |

**G3a 阶段附加判据**：A9 全量回收；friend 计数 0（island/dock/app）；port 清单逐项核对；预览首帧比例、下标映射、浮层互斥用例；旧 API 删除后编译零警告。

### 阶段 4：补齐项与工程收尾

| 任务 | 内容 | 验收 |
| --- | --- | --- |
| T4.1 | L2/L3 用例补齐、删除恒真断言、定点变异 | A2、变异记录 |
| T4.2 | /WX 全量 + external:W0 | A1 |
| T4.3 | 日志轮转 + 崩溃转储 | 故障注入 |
| T4.4 | README 重写 | A14 |
| T4.5 | 夹具 GUID、gitignore（含 *.dmp）、行尾固定 | 静态审计 |
| T4.6 | 死代码、重复常量、注释矛盾、WIC/环境变量/格式缓存、无界表 | 静态审计 + 创建次数断言 |
| T4.7 | 媒体 WinRT 超时（G10） | 假异步源单测 |
| T4.8 | 沉浸扫描事件驱动与降频（G11） | 假时钟调用计数 |
| T4.9 | 菜单/提示生命周期令牌（G27） | 假宿主单测 |
| T4.10 | App 退出路径与早期失败清理 + 主题菜单表格化 | 逐路径资源检查 |
| T4.11 | 静态门禁：手写 extern、裸 DeleteFileW 白名单、裸捕获、metrics 常量 | 审计通过 |

**G4a 阶段附加判据**：A14、变异记录、静态门禁全绿、A1 全量 /WX。

### 依赖与门禁

- 阶段 1 全部任务完成前不得开始阶段 2 编码；阶段 2 完成前不得开始阶段 3；阶段 3 完成前不得开始阶段 4 的发布相关任务
- 每阶段门禁 = A1 + A2 + A11 + A13 + Gn a
- 阶段 2 不删除任何旧 API；旧 API 在阶段 3 末（T3.9）统一删除
- 阶段 2/3 新增用例随任务同批交付；T4.1 只补存量

---

## 5. 禁止清单（红牌）

| 编号 | 禁止 | 替代 | 判定方式 |
| --- | --- | --- | --- |
| R1 | 忽略 JoinFor 结果后写盘或投递 | 只读终态 + 单写者 | 审计 + A6 |
| R2 | 分离线程访问宿主/裸 this/裸 HWND | 值/shared_ptr + NotifyTarget | 静态扫描 `[this]`、`[this,`、`[=]`、`&` 捕获与 HWND 成员 |
| R3 | UI 线程无界 join | 有界并行等待 | 全量 join 审计 |
| R4 | 默认值覆盖 Unreadable | 可写性闸门 | A8 |
| R5 | 索引不可读/为空时回收 | 先对账后回收 | A5(c)(d) |
| R6 | 完整负载常驻内存 | 预览级缓存 + 读盘 | A7 |
| R7 | 无预算解码 | 像素/字节双预算 | 解码单测 |
| R8 | 兜底尺寸进入首帧可视布局 | 上次成功尺寸或不计入 | T3.6 断言 |
| R9 | 一个失败触发全设备重建 | 失败域 | A10 |
| R10 | 绘制内 SetWindowPos/Refresh | 帧末提交 | 直调点清单 |
| R11 | 手工 MarkShown 或第二套呈现状态（已迁移窗口） | 三轴模型 | 阶段 2 仅 Overlay；阶段 3 起全量 |
| R12 | 多布尔表达延迟边沿 | DeferredCommand | 审计 + 单测 |
| R13 | 先写状态后判守卫 | 守卫在前 | 单测构造早退路径 |
| R14 | 新增 friend 或协作者互调 | 状态注入 + port | 本阶段新增 0 且清单内归零 |
| R15 | 新增无界缓存/表 | 容量 + 淘汰 | D3.6 表核对 |
| R16 | theme.h 新增布局常量 | 领域 metrics | check-metrics 脚本 |
| R17 | 静默丢弃用户动作（写盘/复制/固定/拖放） | 结果通道 | A15 + D3.9-3 |
| R18 | 恒真断言/复刻实现期望 | 独立来源/性质断言 | 定点变异全覆盖 |
| R19 | 注释当契约 | 类型/断言/测试 | 检查项清单：契约语句须有断言或类型引用 |
| R20 | 门禁仅配置期或负例只扫 fixtures | 真实扫描 + 六类负例 | A3/A4 |
| R21 | 发布不清理 dist、不校验版本/哈希 | D3.12 | A12 |
| R22 | 放宽警告或跳过测试 | 修根因 | A1/A2 |
| R23 | 与产品约束冲突 | 遵守附录 F | 附录 F 逐条核对 |
| R24 | 偏差登记用于红牌条款 | 禁止 | 阶段评审表 |

---

## 6. 验收与审计模板

1. **A9 帧循环清单**：`入口文件:行 | FrameScene 构造点 | ShouldContinueFrame 用例名 | 备注`
2. **A10 失败策略清单**：`域 | 连续次数 | 动作 | 用例名`
3. **A13 红牌表**：R1-R24 逐条 `结论 | 证据位置 | 结论人`
4. **A14 README 表**：`README 句子 | 实现位置或单测名 | 结论`
5. **A11 白名单**：`符号 | 组(既有/新增) | 类型(MISSING/EXTRA) | 理由 | 批准人 | 到期阶段`
6. **能力清单**：`能力 | IDComposition | WUC | 判据 | 用例名`
7. **直调点清单**：`原调用点 | 改为 RequestDraw 的 dirty | 验证方式`
8. **变异记录**：`断言名 | 文件:行 | 变异 diff | 失败输出 | 结论`
9. **friend 清单**：`文件 | 当前 friend 数 | 目标 0 | 证据`
10. **A2 映射表**：`新增用例 | 对应分支 | 断言名`

---

## 7. 变更控制与回退

### 7.1 偏差与行为变更登记

- 仅适用于非红牌条款；红牌不接受登记
- 格式：`条款 | 偏差原因 | 影响 | 替代验收 | 绑定阶段 | 批准人`
- 单阶段偏差上限 3 条；超期未消除或超上限即阻断该阶段
- 偏差不得降低验收判据强度

**行为变更登记（须产品裁决；阶段 1 开始前完成裁决，逾期按登记目标执行）**

| 编号 | 变更 | 现状 | 目标 | 可见影响 |
| --- | --- | --- | --- | --- |
| 7.1-1 | Entering 内再次 Show 不重置入场进度 | BeginReveal 复位进度与透明度 | 只跟随锚点/尺寸 | 修复重复展示闪回 |
| 7.1-2 | Resume 只清抑制标志、不自动入场 | 现状同 | 保持现状 | 无 |
| 7.1-3 | Slide 完成时 presence 收敛 | 任务栏退场后仍为 Shown | 与可见性同源 | 内部一致性，用户不可见 |
| 7.1-4 | 孤儿回收两阶段 | 启动即删 | 连续 2 次未引用才删 | 磁盘略增，避免误删 |
| 7.1-5 | 索引不可读/为空时禁写与禁回收 | 部分路径仍写/删 | 只读终态 | 保护数据；日志提示 |
| 7.1-6 | 预览取消 1920×1080 兜底 | 无尺寸时用兜底 | 不计入卡片，补测 | 首帧不拉伸；可能延迟出现 |
| 7.1-7 | 新增容量常量（文件状态 2048、图标尝试 512） | 无界 | 有界 LRU | 长时运行内存可控 |

7.1-2、7.1-3、7.1-7 不构成用户可见变更；其余须产品确认。

### 7.2 回退

| 场景 | 回退步骤 |
| --- | --- |
| 状态模型重构 | 转发壳保留至阶段 3 末；按任务粒度提交；单任务可回退 |
| 索引格式迁移 | 新格式带版本头；旧读取器保留至阶段 2 结束；回退删新格式并恢复备份 |
| 线程模型迁移 | 单服务迁移；回退恢复该服务旧实现文件 |
| 渲染基类 | PresenceController 与旧路径同任务并行，外化用例全绿且 diff 齐备后删旧路径 |
| 发布链路 | 回退脚本版本；发布记录区分版本，安装包文件名不变 |

回退触发：A1/A2 连续两次失败、阶段门禁任一判据失败、出现 P0。

---

## 8. 附录

### A. 接口草案

```cpp
struct RevealSpec { POINT anchor; float start_scale; bool scale_content; float duration; };
struct SlideSpec { int hide_offset_px; float duration; };
struct ShowRequest { std::variant<RevealSpec, SlideSpec> motion; bool immediate; };
struct ExitSpec { float duration_scale; float duration_seconds; int hide_offset_px; bool immediate; };

template <typename Key, typename Value>
class ResourceCache {
public:
    explicit ResourceCache(size_t capacity);
    Value* Find(const Key& key);
    void Insert(const Key& key, Value value);
    void Clear();
    size_t size() const;
};
```

### B. 呈现转换矩阵

见 D3.3；实现由同一张表生成或断言。

### C. 问题→任务→验收矩阵

| 问题 | 设计条款 | 任务 | 验收 |
| --- | --- | --- | --- |
| P0-1 | D3.5 | T1.3/T1.5/T1.6 | A5 |
| P0-2 | D3.4 | T1.7 | A6 |
| P0-3 | D3.6 | T1.6 | A7 |
| P0-4 | D3.1 | T1.8 | A3/A4 |
| P0-5 | D3.12 | T1.8 | A12 |
| P0-6 | D3.5/D3.9 | T1.4 | A8/A15 |
| G1 | D3.2 | T3.0/T3.1/T3.4 | friend 计数 0、port 清单 |
| G2 | D3.3 | T2.1/T3.1 | 转换表单测 |
| G3 | D3.2 | T3.8/T4.10 | 白名单 |
| G4 | D3.4 | T1.1/T1.2 | A6 |
| G5 | D3.7 | T2.3 | 能力清单 |
| G6 | D3.8 | T2.7 | check-metrics |
| G7 | D3.5 | T1.5/T1.6 | A5 |
| G8 | D3.5 | T1.4 | A8 |
| G9 | D3.6 | T1.6 | A7 |
| G10 | D3.4 | T4.7 | 假源单测 |
| G11 | D3.4 | T4.8 | 假时钟计数 |
| G12 | D3.4 | T1.5 | A5/A8 |
| G13 | D3.4 | T1.1/T1.2 | 线程登记表 |
| G14 | D3.6 | T1.5 | 解码预算单测 |
| G15 | D3.7 | T2.2 | 重入 spy |
| G16 | D3.7 | T2.2 | 单次绘制 spy |
| G17 | D3.7 | T2.4 | 键正确性 + 淘汰用例 |
| G18 | D3.7 | T2.3 | A10 |
| G19 | D3.4 | T2.6 | 生命周期单测 |
| G20 | D3.8 | T2.7 | 全字段单测 |
| G21 | D3.7 | T2.5 | 层栈断言 |
| G22 | D3.7 | T2.6 | 帧续驱条件单测 |
| G23 | D3.3 | T3.2 | 帧序列断言 |
| G24 | D3.10 | T3.2 | 几何断言 |
| G25 | D3.3 | T3.2 | 可见性同源断言 |
| G26 | D3.4 | T3.3 | 布防计数 + 预算断言 |
| G27 | D3.4 | T4.9 | 假宿主单测 |
| G28 | D3.3 | T3.1 | 状态迁移单测 |
| G29 | D3.10 | T3.4 | 手势栈断言 |
| G30 | D3.10 | T3.6 | 首帧比例 |
| G31 | D3.10 | T3.6 | 换页测量 |
| G32 | D3.2 | T3.5 | diff 用例 |
| G33 | D3.10 | T3.7 | 谓词用例 |
| G34 | D3.10 | T3.7 | 先枚举确认再定规则 |
| G35 | D3.7 | T3.7 | 容量上限断言 |
| G36 | D3.11 | T4.1 | A2 |
| G37 | D3.11 | T4.2 | A1 |
| G38 | D3.9 | T4.3 | 故障注入 |
| G39 | D3.12 | T4.4 | A14 |
| G40 | D3.11 | T4.5 | 静态审计 |
| G41 | D3.7/D3.9 | T4.6 | 创建次数断言 |
| G42 | D3.6 | T4.6 | 容量断言 |
| G43 | D3.8 | T2.7/T3.0/T3.1/T3.4 | 强类型审计 |
| G44 | D3.12 | T4.6 | 注释核对 |
| G45 | D3.4 | T3.1 | 调用点标注审计 |

### D. 术语表

见第 0 章。

### E. 公开面白名单（初始）

**既有头文件（MISSING）**

| 符号 | 类型 | 理由 | 到期阶段 |
| --- | --- | --- | --- |
| `kDockClass` 等 7 个窗口类名常量 | MISSING | 既有结构治理迁移（theme.h → base/window_classes.h） | 已生效 |
| `CompositedWindow::Presence` 枚举及枚举值 | MISSING | 三轴模型替换 | 阶段 3 |
| `CompositedWindow::presence()`（旧签名） | MISSING | 返回类型变更 | 阶段 3 |
| `CompositedWindow::presence()`（返回 `PresenceState`） | EXTRA | 新签名 | 阶段 3 |
| `CompositedWindow::MarkShown` | MISSING | SlideCompleted 边沿 | 阶段 3 |
| `CompositedWindow::RevealIn/RevealFadeIn/RevealOut/RevealOutNow/SlideIn/SlideOut` | MISSING | 合并为 Show(Reveal)/Show(Slide)/Exit 命令 | 阶段 3 |
| `CompositedWindow::Show(int)` | MISSING | 由 Show(ShowRequest) 取代 | 阶段 3 |
| `CompositedWindow::Show(ShowRequest)`、`Exit(ExitSpec)` | EXTRA | 新呈现命令 | 阶段 3 |
| `Painter::EndFrame`、`Painter::BeginSubsurfaceFrame`、`Painter::EndSubsurfaceFrame` | EXTRA | 层栈配对与条带子表面（既有头新增方法） | 阶段 2 |
| `CompositedWindow` 构造注入 `RenderBackend` 的重载 | EXTRA | 测试 seam 与后端注入 | 阶段 2 |
| `ComputePreviewLayout` 输出映射参数 | MISSING（签名变更） | 预览下标重映射 | 阶段 3 |

**新增头文件（EXTRA；按阶段限定）**

| 符号 | 理由 | 到期阶段 |
| --- | --- | --- |
| `PresenceController`、`PresenceState`、`MotionKind`、`PresenceAxes`、`ShowRequest`、`RevealSpec`、`SlideSpec`、`ExitSpec` | 呈现模型 | 阶段 2 |
| `FrameDriver`、`FrameScene`、`DrawDirty`、`DrawAction`、`DrawFailureDomain`、`StripFailureAction` | 帧调度与失败策略 | 阶段 2 |
| `RenderBackend`、`ILayerHost`、`SurfaceBroker`、`DrawFailurePolicy` | 渲染后端 | 阶段 2 |
| `ResourceCache` | 缓存 | 阶段 2 |
| `WorkerThread`（含 `JoinAll`）、`WorkerToken`、`NotifyTarget`、`IndexWriter`、`StoreLoad`、`ReadStatus`、`IIndexBackend`、`IClipboardSource` | 基础设施与 seam | 阶段 1 |
| `EntranceTimeline`、`ResetKind` | 入场时间线与复位变体 | 阶段 3 |
| `HoverId`、`HoverKind` | 命中强类型 | 阶段 3 |
| `IslandHost`（含 `OpenPathAsync/CopyEntry/RequestThumbnail`）、`DockViewPort`、`DeferredCommand`、`AppHostServices` | 协作者窄接口与延迟命令 | 阶段 3 |

A11 单一分阶段判据：阶段 N 结束时，新增头公开符号集合必须等于白名单中"引入阶段 ≤ N"的条目集合；既有头 diff 的非白名单 MISSING/EXTRA 为 0；撤销阶段 ≤ N 的 MISSING 必须已消失。白名单外变化一律阻断。A11 基线在 T1.8 启动时冻结，先于 T1.1。

白名单外变化一律阻断。MISSING 行的阶段为撤销阶段；EXTRA 行的阶段为引入阶段。

A11 基线在 T1.8 启动时冻结，先于 T1.1。`public-surface-baseline.txt` 与 `public-surface-whitelist.txt` 入库；`public-surface-snapshot.txt` 为生成物（每次检查重写），不入库。

### F. 产品约束清单（R23 判定出处）

1. 发布文件名不含版本号（`Glasswing-Setup.exe`）
2. 禁止暖白/米白/奶油白等偏黄浅色底；大面积底色仅纯白
3. 按钮任何状态无阴影、无渐变、无发光；可点击元素 `cursor: pointer`，禁用 `not-allowed`
4. 错误与危险语义用状态红文字直陈，不加底色框与图标
5. 全局宽体字体；滚动条全部隐藏
6. 灵动岛点击空白关闭、无关闭按钮；面板类展开从入口缩放生长
7. 拖动全程普通箭头；拖拽影像无底板
8. 灵动岛提示宽度固定 156dip、文案右对齐、右内边距 28dip
9. 发布产物不包含 LICENSE 等额外文件
10. 严格禁止实机/GUI 验证与桌面实测
11. README 面向最终用户，不出现开发内部细节
12. 测试与日志与生产环境完全隔离

---

## 9. 评审记录

| 轮次 | 视角 | 结论 | 处置 |
| --- | --- | --- | --- |
| 1 | 架构、并发、渲染、工程、完整性 | 31 阻断 | 并入 v1.1 |
| 2 | 工程、完整性 | 有条件放行 | 并入 v1.2 |
| 2 | 架构、并发、渲染 | 不允许（6 新阻断） | 并入 v1.3 |
| 3 | 架构+并发、渲染+交互、完整性 | 不允许（17 阻断） | 已并入 v1.4：转换表全函数、迁移顺序与转发壳、附录 E 分组与单值到期、port 清单、Empty 闭环、租约/预算数值、A11 双组口径、门禁编号判据、计数证据替换、条带签名、预览登记、文档卫生 |
| 4 | 终审复核 | 不允许（架构并发 4 阻断、渲染工程 9 条） | 已并入 v1.5：A11 EXTRA 改引入阶段语义、E 符号集补全、port 私有继承与内容能力、停机阶段 0 Flush、JoinAll 并行预算、Queue 豁免、转换表 QuitBegin/Suppress/单位、Overlay 拆分、条带失败策略、G1a 补 A3/A4/A12、E 表 Show/Exit 与分组纠正、预览容量口径 |
| 5 | 最终确认 | **允许进入编码** | 已落地 4 处文本同步：JoinAll 归阶段 1、A11 摘要分阶段、删除重复句、抑制标志归属、Detached 补齐 dirty_on_exit |
