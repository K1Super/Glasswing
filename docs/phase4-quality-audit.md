# 阶段 4 质量收尾审计（G4a）

> 基线：`docs/top-tier-production-plan.md` v1.6 阶段 4（T4.1-T4.11）
> 约束：不做实机/GUI 验证；只以构建、单测、故障注入与静态审计作为证据
> 结论时间：2026-12-24

## 0. G4a 判据总览

| 判据 | 结论 | 证据 |
| --- | --- | --- |
| A1 全量 `/WX` | 通过 | `cmake --build build --config Release --clean-first` 退出码 0，日志无 `warning C`/`warning LNK`；注入 `C4101` 后出现 `error C2220` 并中断构建 |
| A2 测试 | 通过 | `checks=2965 failures=0`（阶段 3 基线 2863；新增 96 条、删除 1 条恒真断言并替换为 2 条性质断言；实机验证再补 6 条） |
| A11 公开面 | 通过 | `public-surface.ps1 -Mode check -Phase 4`：`surface check: OK`（baseline 2147 / current 3000，阶段 4 新头、`WicFactoryCreationCount` 与实机修复新增 `DibPixelLayout` 已登记） |
| A13 红牌 | 通过 | 见 §7 R1-R24 逐条结论 |
| A14 README | 通过 | `docs/phase4-readme-a14.md` 逐句对应实现位置或单测名；删除 4 处无法验证的表述 |
| 变异记录 | 通过 | `docs/phase4-mutation-record.md` 8 条定点变异，均实测失败并恢复 |
| 静态门禁 | 通过 | 真实扫描 262 文件退出码 0；`extern`/`capture`/`delete` 三条规则各自注入负例均触发；`gw_metrics` 进入 ctest |
| ctest | 通过 | 10/10（含 7 类门禁负例与 `gw_metrics`） |

## 1. T4.1 用例补齐与恒真断言

- 删除 `Check(true, "数据对象销毁时平衡释放 IStream 存储介质")`，改为自行持有 `IStream` 探针，断言 `data.Reset()` 前后引用计数 3 → 2。
- 新增 L2 用例：剪贴板历史索引恢复/移除/清空、不可读索引保护；截图库索引恢复/移除/结构版本/代际。
- 新增 L3 冒烟：`RemainingMs`、模块/进程映像路径、`--quit` 无实例返回码。
- 定点变异 8 条：文本上限、索引同版本、ReadStatus 映射、进程名归一化、截图提示窗口边界、SlideCompleted 发射者、命令队列重入、可见性短路。

## 2. T4.2 全量警告即错误

- `gw_common` 统一 `/W4 /WX /permissive- /Zc:__cplusplus /external:W0 /external:env:INCLUDE`。
- cppwinrt 头改为 `SYSTEM` 注入（生成工程 `ExternalWarningLevel=TurnOffAllWarnings`、`/external:I`）。
- 负例：`src/base/log.cpp` 注入未使用局部变量 → `error C2220` + `warning C4101`，恢复后构建归零。

## 3. T4.3 日志轮转与崩溃转储

- 新增 `base/log_internal.h/.cpp`：`ShouldRotateLog`（8MB 边界含等号）、`RotateLogFiles`（当前 → `.1`，最旧丢弃，最多 5 份）、`CrashRingBuffer`（固定 200 条）、`WriteCrashDump`（`MiniDumpWriteDump` + 相邻 `crash-<pid>.log`）。
- `Log` 写入点登记环形缓冲；启动前与运行中达到上限均轮转；`Shutdown` 后写入 no-op；未处理异常过滤器在 `Initialize` 安装、`Shutdown` 撤销。
- 故障注入：测试以 `RtlCaptureContext` + 合成 `EXCEPTION_RECORD` 调用真实 `MiniDumpWriteDump`，断言 `.dmp` 非空且 `.log` 含最近 200 条；另预置 8MB 文件断言初始化即轮转。

## 4. T4.4 README 重写

- 删除与实现矛盾的“播放中延长到 12 秒”（实现为播放期完全不自动收起）、无法断言的视觉描述与 Z 序表述。
- 数据表补充日志轮转与崩溃转储路径；安装/构建/测试命令保持可执行。

## 5. T4.5 夹具与行尾

- 测试临时根改用 `CoCreateGuid` 唯一目录，仍位于系统临时目录，结束 `remove_all`。
- `.gitattributes`：`* text=auto eol=lf`，二进制与 `.dmp` 显式标记；`.gitignore` 增加 `*.dmp` 与 `logs/`。

## 6. T4.6 死代码、常量、注释与缓存

| 项目 | 结论 |
| --- | --- |
| 死代码 | `/W4 /WX` 下无 `C4505`（无未引用静态函数）；阶段 3 已删除旧呈现 API；`PresenceController` 的 `HoldCompleted/DpiChanged/DisplayChanged` 属 T2.0 冻结契约中的空事件，保留并在契约文档中说明，不按死代码删除 |
| 重复常量 | 岛/任务栏/窗口计时器已集中到 `island_timers.h`/`dock_timers.h`/`window_timers.h`；跨域同名数值（如 300ms 停机预算、30s 重试）语义不同，不合并 |
| 注释矛盾 | 修正 `composited_window_animation.cpp` 与 `island_host.h` 中“阶段 3 末删除旧 API”的过期说明；`WicFactory` 注释改为共享单例 |
| WIC | `image_decode.cpp` 改为进程级共享工厂（故意不析构），新增 `WicFactoryCreationCount` 并断言重复解码不再创建 |
| 环境变量 | `GW_COMPOSITOR_OFF`、`GW_STRIP_OFF` 改为函数内静态只读一次 |
| 剪贴板格式 | `ClipboardFormat` 已有缓存；`drag_source.cpp` 的 `CFSTR_PERFORMEDDROPEFFECT`/`CFSTR_PASTESUCCEEDED` 改为静态注册 |
| 无界表 | 图标尝试表封顶 512、文件状态表封顶 2048（`TrimBoundedMap` 淘汰最旧）；图标缓存 256 LRU、Painter 各桶 `TrimCache`、预览表随模型清理、剪贴板文本缓存受 50 条上限约束 |

新增断言：`TrimBoundedMap` 容量/淘汰/未越界 3 条，WIC 创建次数 2 条。

## 7. T4.7-T4.9 平台与交互补齐

- T4.7：新增 `media/async_wait.h`（3s 总预算、200ms 切片，超时 `Cancel`），替换媒体会话全部 6 处 `.get()`；会话管理器请求超时后短退避 5 秒，避免 900ms 轮询反复占用工作线程；假异步源断言超时取消、完成取值、已失败立即返回、空输出拒绝。
- T4.8：新增 `immersive_schedule.h`，兜底采样按稳定样本 1s→2s→5s 退避，前台/几何/cloak 事件路径保持即时；假时钟 12 秒仅采样 6 次。
- T4.9：新增 `base/lifetime_token.h`；岛与任务栏菜单回调只捕获弱令牌，控制器销毁后迟到命令安全丢弃。

## 8. T4.10 App 退出路径与主题菜单

**早期返回资源检查**

| 路径 | 已持有资源 | 清理证据 |
| --- | --- | --- |
| `--quit`（创建服务后返回） | 7 个服务 `unique_ptr` | `App::~App → Shutdown`：服务请求停止/等待/重置，窗口与互斥体为空，OLE 未初始化 |
| OLE 初始化失败 | 服务、日志 | 日志已初始化并记录 `hr`；`ole_initialized_=false`；析构走同一 `Shutdown` |
| 已有实例 | 服务、日志、互斥体已关闭、OLE 已初始化 | 手动 `OleUninitialize` 并清标志；析构 `Shutdown` 不再重复反初始化 |
| 宿主窗口创建失败 | 服务、日志、OLE、数据目录 | `Shutdown()` 幂等执行；`host_` 为空不 `DestroyWindow`，WTS 未注册 |
| 图形初始化失败 | 上述 + 宿主窗口 | `Shutdown()` 销毁宿主、释放窗口/服务、`Graphics::Shutdown` 对空对象安全 |
| 界面创建失败 | 上述 + 部分窗口 | `Shutdown()` 逐个 `reset` 已创建窗口并停止作业 |

- 日志初始化前移到 OLE 之前，早期失败均有本地证据；截图库/剪贴板启动失败写 WARN 并降级运行（存储内部保留现场）。
- 主题菜单改为 `app/theme_menu.h` 唯一映射表（托盘构建、命令分发、单选范围共用），`static_assert` 保证命令连续且与表项等长；新增 12 条断言。

## 9. T4.11 静态门禁扩展

`cmake/layer_gate.cmake` 新增两条规则，并对既有 `delete` 规则做负例复核：

| 规则码 | 判定 | 负例（实测首条错误） |
| --- | --- | --- |
| `extern` | 除 `extern "C"` 外的手写 extern 声明 | `layer violation: extern: base/log.cpp` |
| `capture` | `[=]` 隐式按值捕获 | `layer violation: capture: base/log.cpp` |
| `delete` | `platform/clipboard|platform/capture` 裸 `DeleteFileW` 超出登记数 | `delete: platform/clipboard/clipboard_image.cpp (6 raw DeleteFileW, allowed 5)` |

- 裸删除全量清点：白名单内 `clipboard_history.cpp=1`、`clipboard_image.cpp=5`；白名单外仅 `store_format.cpp`（临时文件回滚 ×2）、`image_decode.cpp`（转换失败）、`store_state.cpp`（`SafeDelete` 唯一实现点）。
- `metrics` 常量：`check-metrics.ps1` 作为 `gw_metrics` 进入 ctest（10/10 通过），主题目录外的布局 constexpr 继续被拒绝。
- 真实扫描：262 文件 ≥ 阈值 220，退出码 0。

## 10. 红牌自查（R1-R24）

| 编号 | 结论 | 证据 |
| --- | --- | --- |
| R1 | 未触犯 | 全部线程停机先 `RequestStop` 再预算内 `JoinFor`；分离态只读（阶段 1 用例保持绿） |
| R2 | 未触犯 | 媒体/索引/截图线程只持有 `shared_ptr` 状态与 `NotifyTarget`；新增门禁禁止 `[=]`；菜单改弱令牌 |
| R3 | 未触犯 | `JoinAll` 共享预算用例；App 统一 2s 截止 |
| R4/R5 | 未触犯 | 六态 `LoadStore` + `ReadOnly`；截图/剪贴板回收计数用例 |
| R6/R7 | 未触犯 | 文本缓存 64KB 上限；解码维度预算与截图索引用例 |
| R8 | 未触犯 | 预览首帧比例与重映射用例（阶段 3） |
| R9 | 未触犯 | `DrawFailurePolicy` 穷举（阶段 2） |
| R10 | 未触犯 | 直调点清单（阶段 2）+ `FrameDriver` 单入口 |
| R11 | 未触犯 | 三轴呈现模型；旧 API 已删除（阶段 3） |
| R12 | 未触犯 | `DeferredQueue`/`DockCommandQueue` 快照结算用例 |
| R13 | 未触犯 | 转换表守卫前置用例 |
| R14 | 未触犯 | friend 计数 0；阶段 4 未新增 friend |
| R15 | 未触犯 | 图标尝试 512、文件状态 2048、Painter 分桶 LRU |
| R16 | 未触犯 | `gw_metrics` ctest 通过 |
| R17 | 未触犯 | 复制/固定/暂存结果通道用例 |
| R18 | 未触犯 | 恒真断言已删；8 条定点变异全部被捕获 |
| R19 | 未触犯 | 契约以类型/断言/测试表达；过期阶段注释已修正 |
| R20 | 未触犯 | 真实扫描 + 七类负例；新增规则亦做注入复核 |
| R21 | 未触犯 | 发布脚本清 dist、版本与 SHA256 校验（阶段 1） |
| R22 | 未触犯 | `/WX` 全量且无抑制；测试全绿 |
| R23 | 未触犯 | 未改变对外行为、UI 与产品决策 |
| R24 | 未触犯 | 阶段 4 无偏差登记 |

## 11. 全量回归命令与结果

| 命令 | 结果 |
| --- | --- |
| `cmake --build build --config Release --clean-first` | 退出码 0，0 警告 |
| `build\Release\GlasswingTests.exe` | `checks=2965 failures=0` |
| `ctest --test-dir build -C Release --output-on-failure` | 10/10 通过 |
| `cmake -DGW_GATE_ROOT=<repo>/src -DGW_GATE_MIN_FILES=220 -P cmake/gate_check.cmake` | OK（262 文件） |
| `pwsh -NoProfile -File scripts/public-surface.ps1 -Mode check -Phase 4` | OK |
| `pwsh -NoProfile -File scripts/check-metrics.ps1` | OK（128 文件） |

## 12. 代码评审

- 评审报告：`review-92b060c9-fc98-46ff-8b16-636fdbdea52a`（工作区快照，218 文件，0 findings）。
- 评审过程中修复：会话管理器超时后 5 秒短退避（避免 900ms 轮询反复等待 3 秒）、崩溃路径改为原子路径快照（避免异常时回退默认目录）、菜单生命周期令牌的存活性判断改为原子类型。
- 保留候选（异步失败不重复取消、文件状态同刻淘汰、崩溃兜底路径）由两名验证者独立判定为设计权衡或不可达路径，2/2 排除。

## 13. 实机启动验证（用户要求，2026-12-24）

- 现象：Release 启动约 1 秒后以 `0xC0000005` 退出；两次启动均生成崩溃转储。
- 定位：用 `cdb` 读取故障线程上下文，栈为 `App::Run → SceneController::ApplyAppearance → SceneController::UpdateProbeState → BackdropProbe::Start → std::lock_guard<std::mutex>`，空互斥体来自空 `state_`。
- 根因：T1.7 将环境光采样体迁入 `shared_ptr<State>` 后，`BackdropProbe` 构造函数仍是 `= default`，`state_` 从未创建；首次 `ApplyAppearance` 启动探针即解引用空状态。
- 修复：构造函数初始化 `state_(std::make_shared<State>())`；新增 `TestBackdropProbeLifetime` 覆盖暂停、恢复与取结果，防止再次回归。
- 验证：Release 重新构建后通过 Explorer 启动，进程存活且 `Responding=True`；日志出现“灵动岛条带淡出遮罩已就绪”，无新崩溃转储；测试 `checks=2959 failures=0`。
- 说明：该缺陷由真实启动暴露，此前的构建、单测与静态审计未覆盖探针构造路径；修复后未再改动产品行为。

## 14. 实机功能验证（用户要求，2026-12-24）

- 清单与方案：`docs/phase5-live-verification-plan.md`（S/I/C/P/F/M/D/T 共 65 项）。
- 结果报告：`docs/phase5-live-verification-results.md`（55 PASS、10 BLOCKED）。
- 实机修复：
  - `ResourceCache` 使用 `operator&` 取址导致 `ComPtr` 值被清空，全应用自绘文字消失 → 改用 `std::addressof`，新增 3 条回归断言。
  - 剪贴板 `CF_DIB` 的 `BI_BITFIELDS` 被门禁与保存端同时拒绝，常见应用复制图片无法入库 → 新增 `DibPixelLayout` 接受标准 BGRA 掩码，新增 3 条布局断言。
  - 任务栏悬停预览的关闭按钮只入队不结算，点击无效 → 任务栏帧起点统一结算命令，预览回调后请求一帧。
- 回归：clean 构建 0 警告；`checks=2965 failures=0`；ctest 10/10；门禁 262 文件；公开面与 metrics OK。
- 环境已恢复：主题 `reflection`、固定项 9 项、剪贴板 49 条、截图 47 条、暂存清空。
