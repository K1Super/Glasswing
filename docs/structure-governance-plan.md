# Glasswing 结构治理方案（第三版 · 复审修订）

> 门禁负例说明：本文档描述的是 Phase 0-4 历史执行记录。当前门禁负例已在 `docs/top-tier-production-plan.md` T1.8 中替换为六类独立用例（`gw_gate_neg_*`）并注册 `gw_gate_real` 真实扫描，`cmake/gate_negative.cmake` 与 `cmake/gate_fixtures/` 已删除；本文档中的旧脚本名仅作历史对照。

> 状态：**Phase 0–4 已执行完成**（用户已批准全量执行、静态等价验收与 4 项豁免）· 范围：目录、分层、构建目标、依赖门禁、超载文件与 god class 拆分
>
> 执行结果：门禁扫描 216 文件通过；`cmake --build build --config Release --clean-first` 零错误零警告；`GlasswingTests` `checks=1916 failures=0`（基线 1850 + 新增 66）；ctest 2/2 通过；`app.cpp` 706 有效行、`island_window.cpp` 411 有效行、`dock_window.cpp` 741 有效行，全部协作者/模块文件 < 800；`app.h`/`island_window.h`/`dock_window.h` public/protected 声明核对无缺失（仅 `AttachMenu`/`AttachTooltip` 由内联改为类外声明，签名不变；既有头新增私有区前置声明）；`scripts/`、`installer/`、`resources/` 未改动。执行期偏差：模块/协作者采用「友元类 + `owner_` 引用」访问协调者状态；`IslandDropTarget` 定义在 `island_drop_controller.cpp` 并经公开查询判定；`DockDropTarget` 留在 `dock_window.cpp` 且已移除 friend；`tests.cpp` 分文件为可选项未执行；阶段 3 按批次统一验证而非逐协作者单独构建
> 约束：不改变任何对外行为与界面表现；不启动应用、不做 GUI 实机验证；验证只依赖构建 + 单元测试 + 公开面声明审计 + 静态核对

---

## 1. 目标与验收判据

### 1.1 目标

把目录与构建目标恢复为架构的唯一事实来源，使「目录层级 = 依赖方向 = 构建目标」在配置期被强制校验：

- 跨层契约下沉到最低层 `src/base/`，消除 `platform ↔ ui/core` 循环依赖与 `platform/shell/ui → app` 反向依赖
- 每个生产 `.cpp` 只编译一次、只归属一个目标；测试目标不再重编生产源
- `platform`（顶层 68 文件中 `log`/`win_util` 4 文件下沉后剩 64 文件，加 `immersive/` 4 文件共 68）、`ui/core`（38 文件）、`ui/taskbar`（20 文件）按领域建子目录并映射为构建目标
- `menu_window` 与 `tooltip_window` 提升为 `ui/overlay` 共享层，消除 `island → taskbar` 横向直连
- 超载文件 `app.cpp`（2056 有效行）与 god class `IslandWindow`（16 cpp，约 5000 行）、`DockWindow`（4 cpp，约 1650 行）按变更理由拆分为「协调者 + 友元方法组协作者」，全部状态仍由协调者独占，公开面不变
- 配置期依赖门禁可阻断违规，并带可失败的自测与 ctest 负例

### 1.2 验收判据（全部为可判定项）

| 编号 | 判据 | 验证方式 |
| --- | --- | --- |
| A1 | 配置期门禁通过：无未解析 include、无非根相对 include、无未归属或重复归属生产源、无未声明依赖闭包包含、无 rank 违规；扫描覆盖 `src` 下全部 `.cpp/.h`（Phase 1 为 172 文件） | `cmake -S . -B build -A x64` 退出码 0 |
| A2 | 门禁自测通过：5 个样本按规则码精确匹配（合法 0 条；上层包含 `closure` 1 条；未声明兄弟 `closure` 1 条；缺失头 `unresolved` 1 条；声明上层依赖 `rank` 1 条）；ctest 负例 `gw_layer_gate_negative` 以 `PASS_REGULAR_EXPRESSION "layer violation"` 判定通过，且负例脚本内部断言扫描确实报出预期违规 | 配置期自测 + `ctest --test-dir build -C Release -V` |
| A3 | Release 构建零错误零警告，`build/Release/Glasswing.exe` 产出；`build/Glasswing.vcxproj` 的 `AdditionalIncludeDirectories` 含解析出的 cppwinrt 路径 | `cmake --build build --config Release`（当前环境 CMake 4.4 / VS 18 2026；`cmake_minimum_required` 保持 3.25） |
| A4 | 单元测试全绿：`failures=0`，`checks` 不低于 Phase 0 基线（基线摘要写入 `docs/structure-governance-baseline.md`，不入构建目录） | `& .\build\Release\GlasswingTests.exe` 读取末行 `checks=<n> failures=<m>`；`ctest --test-dir build -C Release -V` |
| A5 | 测试目标源清单只有 `src/tests/*.cpp` 5 个，不再出现任何生产 `.cpp` | 核对 `build/GlasswingTests.vcxproj` 的 ClCompile 列表 |
| A6 | 公开面声明审计：仅统计 Phase 0 既有头文件的 **public/protected 区**（命名空间级函数/结构体/类/常量、类 public/protected 方法签名与数据成员、枚举值），提取「限定名 + 归一化声明」多重集（与文件路径无关）做 diff；private 成员、私有方法、Phase 3 新增的协作者/模块/support 头文件均不计入。MISSING 仅允许已登记迁移项（`theme.h` 7 个窗口类常量迁至 `base/window_classes.h`，限定名不变），EXTRA=0；`IslandActions`、`IslandWindow`、`DockWindow`、`App` 的 public/protected 声明不变 | Phase 0 摘要 `docs/structure-governance-baseline.md` 与阶段后 diff 脚本 |
| A7 | 目录治理：「领域」定义 = 已注册目标目录（一目录一目标一领域）；Phase 2 后不存在跨领域平铺目录；Phase 3 新增协作者文件留在同一领域目录内（`ui/island/`、`ui/taskbar/dock/`、`src/app/` 记录实测文件数，单领域不触发跨领域门禁） | 目录与目标表核对 |
| A8 | 有效行硬预算（去空行、去纯 `//` 注释）：`app.cpp` < 800；`island_window.cpp` < 800；`dock_window.cpp` < 800；阶段 3 每个协作者文件 < 800；超限必须在拆分内继续按职责拆出，不允许例外 | 统计脚本（口径与 Phase 0 相同） |
| A9 | 安装包脚本无回归：`scripts/build-installer.ps1` 读取的 `CMAKE_PROJECT_VERSION`/`CMAKE_GENERATOR_INSTANCE` 键、`build/Release/Glasswing.exe` 路径、ctest 退出码判定与 `installer/Glasswing.iss` 产物路径不变；ctest 测试数由 1 变 2（新增负例） | 脚本与 iss 路径核对（不实际打包） |

> 验证边界声明：项目禁止实机/GUI 运行验证。A3/A4/A6 与静态核对是行为等价的主要证据；ctest 不链接 `App`/`IslandWindow`/`DockWindow` 的 Win32/合成路径，不对这三类构成运行时覆盖；阶段 3 以「机械搬迁、不改逻辑、公开面不变、调用顺序静态对照、单测不降」为等价依据。

---

## 2. 现状基线（证据摘要）

- `src` 共 171 个 `.cpp/.h`、32,714 有效行；`platform` 顶层 68 文件 + `immersive/` 4 文件 = 72；`ui/core` 40 文件；`ui/taskbar` 24 文件；`ui/island` 22 文件 / 16 cpp（`island_window*.cpp` 14 个）；`app` 5 文件（`app.h/.cpp` `messages.h` `immersive_guard.h/.cpp`）；`shell` 2 文件
- `CMakeLists.txt` 单一 `Glasswing` 目标混编 87 个生产源；`GlasswingTests` 重编 35 个生产源（合计约 122 次生产源编译）
- 跨层依赖：8 个 platform 头包含 `ui/core/image.h`；`platform/window_catalog.cpp` 与 `shell/single_instance.cpp` 使用 `ui/core/theme.h` 的窗口类名常量；`ui/core` 7 个实现文件包含 `platform/log.h` / `platform/win_util.h`；`app/messages.h` 被 platform 6 cpp、shell（死 include）、ui/core 2 文件、ui/island 1 文件引用
- 窗口类名常量 7 个（`theme.h:212-218`，`kAppName` 在 211 行保留），被 9 个文件使用：`window_catalog.cpp:60-62`、`single_instance.cpp:91`、`app.cpp:271/581/589`、`island_window.cpp:48`、`dock_window.cpp:199`、`menu_window.cpp:42`、`tooltip_window.cpp:35`、`preview_window.cpp:33`、`preview_thumbnail_layer.cpp:63/84`
- 超载/预警：`app.cpp` 2056 有效行（超载阈值 1200）；≥800 共 8 个（`tests.cpp` 1985、`dock_window.cpp` 984、`island_window.cpp` 961、`painter.cpp` 920、`composited_window.cpp` 881、`island_window_input.cpp` 831、`clipboard_history.cpp` 828、`screenshot_store.cpp` 823）
- 公开面：`app.h` 约 63 行函数声明 / 72 个数据成员；`island_window.h` 538 行 / 约 153 行函数声明；`dock_window.h` 233 行 / 约 75 行函数声明；`composited_window.h` 298 行 / 约 50 行函数声明
- 测试：自研断言框架，`src/tests/tests.cpp` 为入口；临时目录夹具位于系统临时目录 `GlasswingTests-<PID>`，不访问真实用户目录
- 工作区：`git status` 14 个修改 + 8 个未跟踪（含本方案文档）

---

## 3. 目标架构

### 3.1 分层与构建目标 DAG（Phase 2 最终形态，27 个目标）

每个目标对应一个目录；目标源文件由 `file(GLOB_RECURSE ... CONFIGURE_DEPENDS ${DIR}/*.cpp)` 自动收集，保证目录下每个 `.cpp` 都被该目标编译，杜绝「新增文件未编入」盲点。`rank` 用于层级校验：目标 `DEPS` 闭包内所有目标 `rank` 必须严格小于本目标；同 rank 目标互不依赖。`Glasswing`、`GlasswingTests` 为兼容 A5/A9 保留原目标名，其余均为 `gw_*`。

系统库分组：
- `SYS_COMMON = shell32 ole32 advapi32 user32 gdi32 shlwapi shcore uuid`，由 `gw_base` 以 `PUBLIC_SYSTEM_LIBS` 暴露，全部目标继承（`uuid` 覆盖各文件使用的 `CLSID_*`）
- 各目标另有 `PRIVATE` 附加库列于表内；`Glasswing` 与 `GlasswingTests` 额外 `PRIVATE` 链接 `SYS_ALL = d2d1 d3d11 dxgi dwrite windowscodecs dcomp dwmapi shlwapi shell32 ole32 oleaut32 propsys user32 gdi32 shcore WindowsApp gdiplus version uuid advapi32 wtsapi32 coremessaging` 兜底

| # | 目标 | 目录 / 源 | rank | 依赖目标（PUBLIC） | 附加系统库（PRIVATE） |
| --- | --- | --- | --- | --- | --- |
| 0 | `gw_base` | `src/base/`：`image.cpp` `log.cpp` `win_util.cpp` | 0 | — | `PUBLIC: SYS_COMMON` |
| 1 | `gw_platform_runtime` | `src/platform/runtime/`：`async_job.cpp` | 1 | `gw_base` | — |
| 2 | `gw_platform_imaging` | `src/platform/imaging/`：`image_decode.cpp` | 1 | `gw_base` | `windowscodecs` |
| 3 | `gw_platform_dragdrop` | `src/platform/dragdrop/`：`drag_source.cpp` `drop_files.cpp` `drop_paths.cpp` | 1 | `gw_base` | — |
| 4 | `gw_platform_backdrop` | `src/platform/backdrop/`：`backdrop_probe.cpp` `backdrop_stats.cpp` | 1 | `gw_base` | `dxgi d3d11` |
| 5 | `gw_platform_media` | `src/platform/media/`：`media_session.cpp` `media_source.cpp` | 2 | `gw_base gw_platform_runtime gw_platform_imaging` | `WindowsApp` |
| 6 | `gw_platform_shell` | `src/platform/shell/`：`app_identity.cpp` `shortcut.cpp` `autostart.cpp` `shell_icon.cpp` `icon_cache.cpp` | 2 | `gw_base gw_platform_imaging` | `version` |
| 7 | `gw_platform_storage` | `src/platform/storage/`：`store_format.cpp` `persistence.cpp` `pinned_store.cpp` `staging_store.cpp` `preferences.cpp` `file_status.cpp` | 3 | `gw_base gw_platform_runtime gw_platform_shell` | — |
| 8 | `gw_platform_desktop` | `src/platform/desktop/`：`window_catalog.cpp` `shell_environment.cpp` `pointer_watch.cpp` | 3 | `gw_base gw_platform_runtime gw_platform_shell` | `dwmapi propsys` |
| 9 | `gw_platform_capture` | `src/platform/capture/`：`screenshot_index.cpp` `screenshot_store.cpp` `folder_watch.cpp` `clipboard_marker.cpp` | 4 | `gw_base gw_platform_runtime gw_platform_imaging gw_platform_storage` | — |
| 10 | `gw_platform_clipboard` | `src/platform/clipboard/`：`clipboard_history.cpp` `clipboard_image.cpp` `clipboard_index.cpp` | 5 | `gw_base gw_platform_runtime gw_platform_imaging gw_platform_dragdrop gw_platform_storage gw_platform_capture` | — |
| 11 | `gw_platform_immersive` | `src/platform/immersive/`：`immersive_classifier.cpp` `immersive_probe.cpp` | 5 | `gw_base gw_platform_capture` | `dwmapi` |
| 12 | `gw_ui_core_geometry` | `src/ui/core/geometry/`：`geometry.cpp` | 6 | `gw_base` | — |
| 13 | `gw_ui_core_motion` | `src/ui/core/motion/`：`motion.cpp` `entrance_timeline.cpp` `hover_fade.cpp` `logo_motion.cpp` `frame_clock.cpp` | 6 | `gw_base` | `dwmapi` |
| 14 | `gw_ui_core_theme` | `src/ui/core/theme/`：`theme.cpp` `contrast.cpp` `theme_transition.cpp` `scene_governor.cpp` | 6 | `gw_base` | — |
| 15 | `gw_ui_core_render` | `src/ui/core/render/`：`graphics.cpp` `painter.cpp` `drag_image.cpp` | 7 | `gw_base gw_ui_core_geometry gw_ui_core_theme` | `d2d1 d3d11 dxgi dwrite dcomp windowscodecs` |
| 16 | `gw_ui_core_composition` | `src/ui/core/composition/`：`composition_surface.cpp` `composition_strip.cpp` | 8 | `gw_base gw_ui_core_render` | `d2d1 dxgi dcomp WindowsApp coremessaging` |
| 17 | `gw_ui_core_window` | `src/ui/core/window/`：`composited_window.cpp` `composited_window_animation.cpp` `composited_window_device.cpp` | 9 | `gw_base gw_ui_core_geometry gw_ui_core_motion gw_ui_core_theme gw_ui_core_render gw_ui_core_composition` | `d2d1 d3d11 dxgi dwrite dcomp dwmapi windowscodecs coremessaging` |
| 18 | `gw_ui_overlay` | `src/ui/overlay/`：`menu_window.cpp` `tooltip_window.cpp` | 10 | `gw_base gw_ui_core_window gw_ui_core_render gw_ui_core_theme` | `d2d1 dwrite` |
| 19 | `gw_ui_taskbar_model` | `src/ui/taskbar/model/`：`dock_model.cpp` | 11 | `gw_base gw_platform_shell gw_platform_storage gw_platform_desktop` | — |
| 20 | `gw_ui_taskbar_preview` | `src/ui/taskbar/preview/`：`preview_layout.cpp` `preview_thumbnail_layer.cpp` `preview_window.cpp` `preview_window_draw.cpp` | 12 | `gw_base gw_platform_desktop gw_ui_core_geometry gw_ui_core_motion gw_ui_core_theme gw_ui_core_render gw_ui_core_window gw_ui_taskbar_model` | `d2d1 dwrite dwmapi` |
| 21 | `gw_ui_taskbar_dock` | `src/ui/taskbar/dock/`：`dock_indicator.cpp` `dock_layout.cpp` `dock_preview.cpp` `dock_window.cpp` `dock_window_draw.cpp` `dock_window_input.cpp` `dock_window_preview.cpp` | 13 | `gw_base gw_platform_shell gw_platform_desktop gw_platform_dragdrop gw_ui_core_geometry gw_ui_core_motion gw_ui_core_theme gw_ui_core_render gw_ui_core_window gw_ui_overlay gw_ui_taskbar_model gw_ui_taskbar_preview` | `d2d1 dwrite dwmapi` |
| 22 | `gw_ui_island` | `src/ui/island/`：`island_click_away.cpp` `island_layout.cpp` 及 `island_window*.cpp` 14 个（共 16 cpp） | 13 | `gw_base gw_platform_clipboard gw_platform_capture gw_platform_media gw_platform_desktop gw_platform_shell gw_platform_storage gw_platform_dragdrop gw_ui_core_geometry gw_ui_core_motion gw_ui_core_theme gw_ui_core_render gw_ui_core_composition gw_ui_core_window gw_ui_overlay` | `d2d1 dwrite dcomp dwmapi coremessaging` |
| 23 | `gw_shell` | `src/shell/`：`single_instance.cpp` | 14 | `gw_base` | — |
| 24 | `gw_app` | `src/app/`：`app.cpp` `immersive_guard.cpp`（阶段 3 增加模块） | 15 | 全部下层库（0–23） | `gdiplus dwmapi oleaut32 propsys wtsapi32 version uuid coremessaging` |
| 25 | `Glasswing` | exe：`src/main.cpp` + `resources/glasswing.rc` | 16 | `gw_app` | `SYS_ALL` |
| 26 | `GlasswingTests` | `src/tests/`：5 个测试源 | 17 | 全部生产库（0–24） | `SYS_ALL` |

依赖图按共享契约归属保持无环：`clipboard_marker` 归 `capture` 使 `clipboard → capture` 单向；taskbar 为 `model → preview → dock` 单向链（`dock` 不直接依赖 `storage`，仅经 `taskbar_model` 传递）；`menu/tooltip` 提升为 `ui/overlay`，`island` 与 `dock` 均依赖 `overlay` 而非互相依赖。

### 3.2 跨层契约下沉（`src/base/`，8 文件）

| 新文件 | 来源 | 内容与依赖自洽性 |
| --- | --- | --- |
| `base/image.h` `base/image.cpp` | `ui/core/image.h/.cpp` | `ImageData` / `ImageRef` / `MakeImageRef` / `NextImageIdentity` / `HashImagePixels`；仅 `<cstdint>/<memory>/<vector>/<atomic>` |
| `base/messages.h` | `app/messages.h` | 全部 `gw::msg` 消息常量与 `kSingleInstanceMessage`；仅 `<windows.h>` |
| `base/window_classes.h`（新建） | 从 `ui/core/theme.h:212-218` 提取 7 个类名常量 | `kDockClass` `kIslandClass` `kTooltipClass` `kMenuClass` `kPreviewClass` `kPreviewThumbClass` `kHostClass`；`theme.h:211` 的 `kAppName` 保留 |
| `base/log.h` `base/log.cpp` | `platform/log.h/.cpp` | 日志门面；实现依赖 `base/win_util.h` 与 Windows SDK |
| `base/win_util.h` `base/win_util.cpp` | `platform/win_util.h/.cpp` | Win32 基础封装；仅依赖 Windows SDK（`shellscalingapi.h`/`shlobj.h`/`shellapi.h` 等）与标准库 |

提取后约束：
- `platform` 不再包含任何 `ui/*` 或 `app/*` 头；`window_catalog.cpp` 改包含 `base/window_classes.h`
- `ui/core` 不再包含任何 `platform/*` 头（改 `base/log.h`、`base/win_util.h`、`base/messages.h`）
- `shell/single_instance.cpp` 改包含 `base/window_classes.h`，删除死 include `app/messages.h`（全文无 `msg::` 引用）
- 9 个使用窗口类名常量的文件显式包含 `base/window_classes.h`（见 3.3 表）；`island_window_draw.cpp:514/518` 使用 `kAppName` 但靠 `island_layout.h` 传递包含，阶段 3 拆出 renderer 后必须显式包含 `ui/core/theme/theme.h`

### 3.3 include 重写规则与规模

统一采用 `src` 根相对全路径，不建转发头。当前仓库全部引号 include 均为根相对，无同目录裸包含、无多行续行、无注释内 include。

| 旧 include | 新 include | 规模（实测） |
| --- | --- | --- |
| `ui/core/image.h` | `base/image.h` | 12 文件 |
| `app/messages.h` | `base/messages.h` | 10 文件改写；`shell/single_instance.cpp` 删除死 include |
| `platform/log.h` | `base/log.h` | 31 文件 |
| `platform/win_util.h` | `base/win_util.h` | 33 文件 |
| `ui/core/theme.h`（仅 platform/shell 两处特例） | `base/window_classes.h` | `window_catalog.cpp:10`、`single_instance.cpp:4` |
| 新增显式包含 `base/window_classes.h` | 常量使用者 | 9 文件：`window_catalog.cpp` `single_instance.cpp` `app.cpp` `island_window.cpp` `dock_window.cpp` `menu_window.cpp` `tooltip_window.cpp` `preview_window.cpp` `preview_thumbnail_layer.cpp` |
| `platform/<旧名>.h` | `platform/<domain>/<旧名>.h` | 59 文件 / 145 行（不含 `log`/`win_util` 与目录不变的 `immersive`；含 `src/tests` 2 文件：`tests.cpp` `signal_tests.cpp`） |
| `ui/core/<旧名>.h` | `ui/core/<domain>/<旧名>.h` | 65 文件 / 138 行（含 `theme.h` 21 文件与 `src/tests` 5 文件；不含已下沉的 `image.h`） |
| `ui/taskbar/menu_window.h` `tooltip_window.h` | `ui/overlay/...` | 5 文件 / 7 行（外部 `app.cpp` `dock_window.h` `island_window_menu.cpp` + 自包含 `menu_window.cpp` `tooltip_window.cpp`） |
| `ui/taskbar/{dock_window,dock_model,dock_layout,dock_indicator,dock_preview,preview_*}.h` | `ui/taskbar/{model,preview,dock}/...` | 外部 `app.h`（`dock_window.h`）、`tests.cpp`（4 个 taskbar 头）+ taskbar 内部 17 文件 |

重写方式：脚本读取显式「旧相对路径 → 新相对路径」映射表（由第 4 章表生成，逐文件覆盖映射，不按 basename 猜测；`ui/core/theme.h` 两处特例与 `window_classes.h` 覆盖表单独列出），只替换行首 `#include` 引号路径，逐行输出未匹配清单；任何未匹配或文件缺失即中止。`git mv` 保留历史，CMake 源清单由目标目录自动收集。

### 3.4 最终目录树

```
src/
├── base/                      image, messages, window_classes, log, win_util
├── platform/
│   ├── runtime/               async_job, job_queue
│   ├── imaging/               image_decode
│   ├── dragdrop/              drag_source, drop_files, drop_paths
│   ├── backdrop/              backdrop_probe, backdrop_stats
│   ├── media/                 media_session, media_source, media_timeline
│   ├── shell/                 app_identity, shortcut, autostart, shell_icon, icon_cache
│   ├── storage/               store_format, persistence, pinned_store, staging_store, preferences, file_status
│   ├── desktop/               window_catalog, catalog_events, shell_environment, pointer_watch
│   ├── capture/               capture_notice, screenshot_index, screenshot_store, folder_watch, clipboard_marker
│   ├── clipboard/             clipboard_history, clipboard_image, clipboard_index, clipboard_internal
│   └── immersive/             immersive_classifier, immersive_probe
├── ui/
│   ├── core/
│   │   ├── geometry/          geometry
│   │   ├── motion/            motion, entrance_timeline, hover_fade, logo_motion, frame_clock
│   │   ├── theme/             theme, contrast, theme_transition, scene_governor
│   │   ├── render/            graphics, graphics_device_rules, painter, painter_cache_policy, drag_image
│   │   ├── composition/       composition_surface, composition_strip, composition_strip_math, surface_policy
│   │   └── window/            composited_window, composited_window_animation, composited_window_device
│   ├── overlay/               menu_window, tooltip_window
│   ├── taskbar/
│   │   ├── model/             dock_model
│   │   ├── preview/           preview_layout, preview_thumbnail_layer, preview_window, preview_window_draw
│   │   └── dock/              dock_indicator, dock_layout, dock_preview, dock_window, dock_window_draw, dock_window_input, dock_window_preview
│   └── island/                island_*（单域单目标）
├── shell/                     single_instance
├── app/                       app, immersive_guard, support/, 阶段 3 模块
├── tests/                     5 个测试源
└── main.cpp
cmake/layer_gate.cmake         配置期门禁函数库（只含函数定义）
cmake/gate_negative.cmake      门禁 ctest 负例脚本
cmake/gate_fixtures/violation/ 负例夹具（含 `low/` `high/` 两个目标目录样本）
```

### 3.5 依赖门禁设计（`cmake/layer_gate.cmake`，只含函数定义）

**目标注册**：`layer_gate.cmake` 只定义函数；`CMakeLists.txt` `include(cmake/layer_gate.cmake)` 后调用：

```
gw_add_target(<name>
    RANK <n>
    DIR <src 下相对目录>
    DEPS <targets...>
    [SYSTEM_LIBS <libs...>]          # PRIVATE
    [PUBLIC_SYSTEM_LIBS <libs...>]   # PUBLIC（仅 gw_base 使用 SYS_COMMON）
    [EXECUTABLE [WIN32] ALLOW_FILES <files...> SOURCES <extra files...>])
```

注册内容：`STATIC` 库或 `EXECUTABLE`（`WIN32` 时直接 `add_executable(... WIN32 ...)`）；库目标源文件 = `file(GLOB_RECURSE ... CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/<DIR>/*.cpp")`；`target_link_libraries(<name> PUBLIC <DEPS...> PRIVATE <SYSTEM_LIBS...>)`；`PUBLIC_SYSTEM_LIBS` 以 `PUBLIC` 链接；统一 `gw_common`（`UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS WINVER=0x0A00 _WIN32_WINNT=0x0A00` 与 `/utf-8 /W4 /permissive- /Zc:__cplusplus`）。`gw_base` 以 `PUBLIC` 暴露 `src` include 根、解析出的 cppwinrt 头路径与 `SYS_COMMON`。`Glasswing` 注册后由专用函数设置 `VS_DPI_AWARE "PerMonitor"`、`resources` 与 `${CMAKE_CURRENT_BINARY_DIR}` include、`resources/glasswing.rc` 及其 `OBJECT_DEPENDS`。`Glasswing` 的 `DIR` 为空、`ALLOW_FILES src/main.cpp` 同时作为编译源；`SOURCES` 另列 `resources/glasswing.rc`。`DEPS` 与 `target_link_libraries` 同源。

**cppwinrt 路径**：沿用注册表 `KitsRoot10` + `CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION` 解析；为空时依次尝试 `C:/Program Files (x86)/Windows Kits/10/Include` 与注册表 Kits 根下 `Include/*/cppwinrt/winrt/base.h`，取最高版本目录；仍找不到则 `FATAL_ERROR`。解析结果挂到 `gw_base` `PUBLIC`。

**唯一归属校验**（`gw_verify_layers()` 在所有目标注册后显式调用）：
1. 收集 `src/**/*.cpp` 与 `src/**/*.h`（不扫描 `resources/`、`build/`、`.rc`）
2. 按已注册 `DIR` 的最长前缀归属；`src/main.cpp` 由 `Glasswing` 的 `ALLOW_FILES` 显式归属；`src/tests/` 归属 `GlasswingTests`
3. 任一文件未归属、匹配多个目标、或出现在多个目标 `SOURCES` → `FATAL_ERROR`；任一 `src` 下 `.cpp` 不在所属目标 `DIR`/`ALLOW_FILES` → `FATAL_ERROR`；目标 `DIR` 下每个 `.cpp` 必须由 glob 纳入该目标（由构造保证）

**include 扫描**：核心纯函数 `gw_gate_scan(<src_root> <targets_spec> <out_errors>)`，`targets_spec` 为字符串列表 `NAME|DIR|RANK|DEP1,DEP2`（避免嵌套列表序列化）：
1. 对每个文件取匹配 `^[ \t]*#[ \t]*include[ \t]*"([^"]+)"` 的行，去掉行尾 `//` 注释，反斜杠归一化为 `/`
2. 以 `/` 开头、以 `./`/`../` 开头、或不含 `/` 的裸文件名 → 报 `non-root include`
3. 解析为 `<src_root>/<include>`，不存在报 `unresolved include`
4. 取被包含文件的归属目标 `U`；`U` 不在当前目标自身或其 `DEPS` 传递闭包内 → 报 `closure`（`include not in dependency closure`）
5. 遍历当前目标 `DEPS` 传递闭包（**不含自身**），任一目标 `rank >= 当前目标 rank` → 报 `rank`（`rank violation`）
6. 每条 include 行最多产出一条错误（按 2→3→4→5 首个命中），汇总后一次性 `FATAL_ERROR`，统一格式 `layer violation: <rule>: <file>: <include> (<detail>)`（不输出行号，避免多行解析歧义）

**配置期自测**：每次配置先 `file(REMOVE_RECURSE)` 清空再在 `${CMAKE_CURRENT_BINARY_DIR}/gw_gate_selftest/` 生成样本根与目标表（样本目录 `low/` `high/` 作为注册 DIR），调用 `gw_gate_scan` 断言：
- 合法样本（`low/a.cpp` 包含 `low/a.h`）错误数 0
- 上层包含样本（`low/a.cpp` 包含 `high/b.h`，`low` 不依赖 `high`）错误数 1 且规则码 `closure`
- 未声明兄弟样本（`low/a.cpp` 包含 `other/c.h`，`other` 未在 DEPS）错误数 1 且规则码 `closure`
- 缺失头样本（`low/a.cpp` 包含 `low/missing.h`）错误数 1 且规则码 `unresolved`
- 声明上层依赖样本（`low` 的 DEPS 含 `high`）错误数 1 且规则码 `rank`
任一断言不成立 → `FATAL_ERROR "layer gate self-test failed"`。

**ctest 负例**：`cmake/gate_negative.cmake` 在脚本模式 include `layer_gate.cmake`（只含函数，可安全加载），调用 `gw_gate_scan` 扫描 `cmake/gate_fixtures/violation/`（`low/a.cpp` 包含 `high/b.h`），若未报出预期 `closure` 违规则 `FATAL_ERROR "gate negative fixture did not fail"`；报出后输出 `layer violation: ...` 并 `FATAL_ERROR "expected gate failure"`（非零退出）。`add_test(NAME gw_layer_gate_negative COMMAND ${CMAKE_COMMAND} -DGW_GATE_SRC=${CMAKE_CURRENT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/gate_negative.cmake)` 配 `PASS_REGULAR_EXPRESSION "layer violation"`。`enable_testing()` 与 `add_test(NAME glasswing_tests COMMAND GlasswingTests)` 保持不变。

**不误伤**：仅扫描引号 include；系统头 `<...>` 不参与；`.rc`、生成文件、`resources/`、`build/` 不扫描；`GlasswingTests` 声明依赖全部生产库，可包含任意生产头。

### 3.6 测试目标改造

- `GlasswingTests` 保留 5 个测试源，保持控制台子系统（不加 `WIN32`）
- 链接全部生产静态库（0–24 共 25 个库；静态库未引用对象不进入链接）与 `SYS_ALL`，替换现有 8 库清单
- 删除测试目标中 35 个生产源条目，总生产源编译次数从约 122 降至 87
- 临时目录夹具语义不变；阶段 4 新增日志/图标/截图测试必须注入临时根或测试替身

---

## 4. 完整文件映射表

### 4.1 base 层（8 文件）

| 旧路径 | 新路径 |
| --- | --- |
| `src/ui/core/image.h/.cpp` | `src/base/image.h/.cpp` |
| `src/app/messages.h` | `src/base/messages.h` |
| `src/platform/log.h/.cpp` | `src/base/log.h/.cpp` |
| `src/platform/win_util.h/.cpp` | `src/base/win_util.h/.cpp` |
| （新建） | `src/base/window_classes.h` |

### 4.2 platform（顶层 64 文件 + immersive 4 文件 = 68，11 域）

| 新路径 | 来源（原 `src/platform/` 下） |
| --- | --- |
| `clipboard/` | `clipboard_history.h/.cpp` `clipboard_image.cpp` `clipboard_index.h/.cpp` `clipboard_internal.h`（6） |
| `capture/` | `capture_notice.h` `screenshot_index.h/.cpp` `screenshot_store.h/.cpp` `folder_watch.h/.cpp` `clipboard_marker.h/.cpp`（9） |
| `dragdrop/` | `drag_source.h/.cpp` `drop_files.h/.cpp` `drop_paths.h/.cpp`（6） |
| `media/` | `media_session.h/.cpp` `media_source.h/.cpp` `media_timeline.h`（5） |
| `shell/` | `app_identity.h/.cpp` `shortcut.h/.cpp` `autostart.h/.cpp` `shell_icon.h/.cpp` `icon_cache.h/.cpp`（10） |
| `desktop/` | `window_catalog.h/.cpp` `catalog_events.h` `shell_environment.h/.cpp` `pointer_watch.h/.cpp`（7） |
| `storage/` | `store_format.h/.cpp` `persistence.h/.cpp` `pinned_store.h/.cpp` `staging_store.h/.cpp` `preferences.h/.cpp` `file_status.h/.cpp`（12） |
| `imaging/` | `image_decode.h/.cpp`（2） |
| `backdrop/` | `backdrop_probe.h/.cpp` `backdrop_stats.h/.cpp`（4） |
| `runtime/` | `async_job.h/.cpp` `job_queue.h`（3） |
| `immersive/` | `immersive_classifier.h/.cpp` `immersive_probe.h/.cpp`（4，目录不变） |

### 4.3 ui/core（38 文件，6 域；`image.h/.cpp` 已移入 base）

| 新路径 | 来源（原 `src/ui/core/` 下） |
| --- | --- |
| `geometry/` | `geometry.h/.cpp`（2） |
| `motion/` | `motion.h/.cpp` `entrance_timeline.h/.cpp` `hover_fade.h/.cpp` `logo_motion.h/.cpp` `frame_clock.h/.cpp`（10） |
| `theme/` | `theme.h/.cpp` `contrast.h/.cpp` `theme_transition.h/.cpp` `scene_governor.h/.cpp`（8） |
| `render/` | `graphics.h/.cpp` `graphics_device_rules.h` `painter.h/.cpp` `painter_cache_policy.h` `drag_image.h/.cpp`（8） |
| `composition/` | `composition_surface.h/.cpp` `composition_strip.h/.cpp` `composition_strip_math.h` `surface_policy.h`（6） |
| `window/` | `composited_window.h/.cpp` `composited_window_animation.cpp` `composited_window_device.cpp`（4） |

### 4.4 ui/overlay 与 ui/taskbar（24 文件 → 4 + 20）

| 新路径 | 来源（原 `src/ui/taskbar/` 下） |
| --- | --- |
| `ui/overlay/` | `menu_window.h/.cpp` `tooltip_window.h/.cpp`（4） |
| `ui/taskbar/model/` | `dock_model.h/.cpp`（2） |
| `ui/taskbar/preview/` | `preview_layout.h/.cpp` `preview_thumbnail_layer.h/.cpp` `preview_window.h/.cpp` `preview_window_draw.cpp`（7） |
| `ui/taskbar/dock/` | `dock_indicator.h/.cpp` `dock_layout.h/.cpp` `dock_preview.h/.cpp` `dock_window.h/.cpp` `dock_window_draw.cpp` `dock_window_input.cpp` `dock_window_preview.cpp`（11） |

### 4.5 不变目录

- `src/ui/island/` 22 文件（16 cpp：`island_click_away.cpp` `island_layout.cpp` + `island_window*.cpp` 14 个；6 头），单域单目标
- `src/shell/` `single_instance.h/.cpp`（1 cpp）
- `src/app/` 5 文件（`app.h/.cpp` `messages.h` 迁出后剩 4 文件，阶段 3 增加模块与 `support/`）
- `src/main.cpp`、`src/tests/` 5 文件

---

## 5. 超载文件与 god class 拆分

统一规则：每次只抽一个协作者/模块；先原样搬移成员与函数体并修正访问路径，不混入逻辑改动；保留原成员名与调用顺序；每步独立提交 + 构建 + ctest；公开头文件对外声明逐项一致。

**协作者模型（5.2/5.3 共用）**：为保持行为等价并避免状态双份所有权，`IslandWindow` 与 `DockWindow` 的全部数据成员留在协调者，协作者是**无状态的友元方法组类**（`class IslandInput { IslandWindow& owner_; ... }`），以 `friend` 访问协调者状态，由协调者在构造时初始化，不持有其他协作者指针；跨组调用统一写 `owner_.<协作者>().Method()`；协调者保留编排函数（`OnFrame` `OnTimer` `OnMessage` `SetModel` 等）。这样既按变更理由拆分了实现文件与类职责，又不迁移任何字段，不改变字段访问顺序。

### 5.1 `app.cpp`（2056 有效行 → App 编排者 + 8 模块 + 2 支撑文件）

**所有权与依赖规则**（执行期定型：友元 + owner 引用，最小化接口改动风险）：
- App 保留全部共享服务、宿主状态与生命周期标志：`instance_` `host_` `mutex_` `ole_initialized_` `shutting_down_` `exiting_` `system_shutdown_` `startup_phase_` `single_instance_message_` `taskbar_created_message_` `preferences_` `graphics_` `screenshots_` `clipboard_` `media_` `environment_` `file_status_` `icons_` `catalog_` `menu_` `tooltip_` `dock_` `island_`
- 模块是 App 的友元类，持 `App& owner_`，经 `owner_.<成员>` 访问 App 持有的服务与状态；模块头文件只前置声明 `App`，模块之间不互相 include 头文件；跨模块调用统一写 `owner_.<模块成员>->Method(...)` 或由 App 编排；`app/support/*.h` 为无状态自由函数支撑头（`gw::app_support` 命名空间），允许模块与 App 包含
- 模块成员为 `std::unique_ptr`，声明在 App 所有服务成员之后（最后声明、最先析构）；在 `Run`/`CreateUi` 中于服务就绪后 `make_unique` 构造；`Shutdown` 在停止回调源（clipboard/screenshots/guard/windows）之后显式 `reset()` 各模块。`screenshots_` 声明在 `clipboard_` 之前的既有顺序不变（`app.h:190-191`）
- 模块生命周期方法统一为：`Initialize/Start`、`RequestStop`、`JoinFor(ms)`、`Reset`、`Flush`（仅持久化模块）、`DetachNotify`（仅 guard）；行为与调用顺序与原 App 逐行等价

| 模块（`src/app/`） | 职责 | 持有状态 | 从 App 迁出的函数 | 注入依赖（由 App 提供） |
| --- | --- | --- | --- | --- |
| `scene_controller.h/.cpp` | 环境光采样、场景稳态、主题解析与下发、延迟结算、探针启停 | `dock_scene_governor_` `island_scene_governor_` `scene_availability_` `scene_request_armed_` `last_scene_request_ms_` `scene_unavailable_streak_` `scene_apply_deferred_` `last_scene_report_ms_` `scene_*_count_` `appearance_` `system_tone_` `dock_scene_` `island_scene_` `appearance_applied_` `probe_` `probe_started_` `session_occluding_` `backdrop_paused_` | `ConfigureSceneGovernors` `ResetSceneBaselines` `RequestSceneSample` `IssueSceneRequests` `ApplySceneSamples` `SettleDeferredSceneApply` `EnterSceneFallback` `ApplyAppearance` `UpdateProbeState` `SyncBackdropProbe` `OnOcclusionChanged` `OnSystemSettingsChanged(area)` `OnDisplayChanged()` `OnResume()` `OnSessionChanged()` `OnPollTick(now)` `RequestStop/JoinFor/Reset/StopProbe` | `Graphics&` `Preferences&` `DockWindow*` `IslandWindow*`；回调 `request_preferences_save` `island_clear` `guard_enabled` `guard_snapshot`（App 转发给 `island_coordinator_`，避免 Scene↔Island 双向 include）；`ApplyAppearance` 内部保持原顺序：先 `dock_->SetAppearance`/`island_->SetAppearance` 再 `RequestSceneSample()` |
| `catalog_monitor.h/.cpp` | 前台/目录 WinEvent 钩子、目录失效合并、settle 计时、兜底轮询 | `foreground_hook_` `catalog_hooks_` `catalog_settle_armed_` `last_catalog_refresh_ms_` `catalog_poll_ticks_`；模块级原子 `g_foreground_host` `g_catalog_host` `g_catalog_event_posted` `g_catalog_lifecycle_event` | `ForegroundEventProc` `CatalogEventProc` `OnCatalogInvalidated` 钩子安装/摘除、settle 计时、`OnPollTick(now)` | `WindowCatalog&` `HWND`；回调 `dock_visible` `on_foreground_changed` `on_catalog_invalidated` |
| `tray_controller.h/.cpp` | 托盘图标注册/注销、托盘菜单构建并返回命令枚举、品牌图标 | `tray_icon_` `tray_added_`；自由函数 `CreateBrandIcon` | `AddTrayIcon` `RemoveTrayIcon` `OnTaskbarCreated` `BuildMenu`（返回命令枚举，App 执行） | `HWND` `HINSTANCE` `Preferences&` 主题/语言查询回调；`on_command` |
| `icon_service.h/.cpp` | 图标提取排队、失败冷却、预载 | `icon_job_` `pending_icons_` `icon_attempts_` | `PreloadPinnedIcons` `QueueFileIcon` `ShouldAttemptIcon` `OnImagesReady` `RequestStop/JoinFor/Reset` | `IconCache&` `PinnedStore&`（经 `library_service_.pinned()`）；回调 `on_pinned_snapshot` |
| `library_service.h/.cpp` | 固定项/暂存/持久化、拖入固定收尾、拖出移动收尾、保存队列、路径 | `pinned_` `staging_` `persistence_` `pin_drop_` `pin_job_` `drag_move_job_` `drag_move_queue_` `root_`；嵌套类型 `PinDropResult` `PinDropState` `StagingMoveQueue`；自由函数 `PreserveUnreadableStore` | `ApplyPinDropResult` `AddStagedFiles` `FinalizeStagingMove` `TakeStagingMoveResults` `QueuePinnedSave` `QueueStagingSave` `QueuePreferencesSave` `DockPin` `DockUnpin` `DockMovePinned` `DockAddDroppedPaths` `RemoveStagedFile` `ClearStagedFiles` `SettingsPath` `PinnedPath` `StagingPath` `Load()` `RequestStop/JoinFor/Flush/ResetJobs/InvalidatePinDrop` | `Preferences&` `WindowCatalog&` `IconCache&` `FileStatusCache*`；回调 `notify_move_finalized(bool)` `on_staging_changed` `on_pinned_changed` |
| `island_coordinator.h/.cpp` | 灵动岛可见性仲裁、沉浸抑制协调器、单实例打开、拖出收尾、延迟恢复 | `guard_` `pending_open_` `sync_guard_after_drag_out_` | `SetIslandVisible` `ShowIslandFromTray` `SyncImmersiveGuardEnabled` `IslandMonitorNeeded` `ApplyIslandAvailability` `ClearIslandSceneForSuppression` `OnIslandDragOutFinished` `OnExitBegin` `OnExitCancelled` `RequestOpen` `SettleStartupPending` `Guard*` 查询（`Enabled/Availability/Snapshot/RequestProbe/OnProbeMessage/NotifyDisplayConfigurationChanged`）与停止（`RequestStop/DetachNotify/JoinFor/Reset`） | `Preferences&` `MediaSession&` `IslandWindow*`；`ScenePort` 窄接口（由 App 实现并转发到 `scene_controller_`）：`ClearIslandScene` `SyncBackdropProbe` `UpdateProbeState` `ResetIslandScene` `RequestSceneSample` `SettleDeferredSceneApply`；回调 `request_preferences_save` `is_exiting` |
| `dock_actions.h/.cpp` | 任务栏外壳动作 | `action_job_` | `DockLaunch` `DockActivate` `DockActivateWindow` `DockCloseWindows` `DockReveal` `RequestStop/JoinFor/Reset` | `ShellEnvironmentCache&` |
| `lifecycle_coordinator.h/.cpp` | 启动/退场动画编排、关机与注销会话处理、显示配置复核计时 | `island_exit_armed_` `display_change_armed_`（`exiting_`/`system_shutdown_`/`startup_phase_` 留在 App，经 `owner_.` 读写） | `PlayStartupEntrance` `WaitForDesktopReady` `PlayExitAndWait` `PumpFor` `HandleSessionEnding` `HandleSessionEnded(wparam)` `OnEntranceDockTimer` `OnIslandExitTimer` `OnDisplayChangeTimer` `ScheduleDisplayConfigurationCheck` | `App& owner_`（友元访问全部共享服务与窗口） |
| `support/lifecycle_support.h/.cpp` | 启动/退出辅助自由函数 | 无 | `HasQuitArgument` `CurrentModulePath` `ProcessImagePath` `CollectOwnHostWindows` `QuitMatchingInstances` `ActivateTopLevelWindow` `IsLikelyTaskbarWindow` `RemainingMs` `HostWindowSearch` | — |
| `support/scene_support.h/.cpp` | 场景判定辅助自由函数 | 无 | `UsesSceneSample` `RingPixels` `SystemInputIdle` | — |
| `app_constants.h` | 定时器 ID 与预算常量 | 常量 | 原匿名命名空间常量（41-81 行） | — |

**App 保留**：`Run`（装配模块与窗口）`CreateHostWindow` `CreateUi`（注入依赖、构造 `IslandActions` 与剪贴板观察者回调，lambda 只捕获模块指针/引用）`HostProc` `HandleHostMessage`（仅路由：各分支调用模块方法，目标 ≤ 180 行）`OnPollTimer`（调用 `scene_controller_.OnPollTick` `catalog_monitor_.OnPollTick`，并保留 `media_.Refresh()`、`island_->TickIdleWatch()`、`dock_->OnForegroundChanged()` 兜底）`Shutdown`（逐条保持原顺序并调用模块停止钩子）`RebuildDock` `SetDockVisible` `SetAppearance`（严格按原顺序编排：`lifecycle_coordinator_->Exiting()` 与 `scene_controller_->Appearance()` 判定 → `scene_controller_->SetThemeKind(kind)`（赋 `appearance_`、写 `preferences_.appearance`、重置 governors 与 `scene_availability_`、`ConfigureSceneGovernors`）→ `library_service_->QueuePreferencesSave()` → `island_coordinator_->SyncImmersiveGuardEnabled()` → `scene_controller_->ApplyAppearance(true, true)` → `scene_controller_->SyncBackdropProbe()`）`BeginExit`（顺序：`lifecycle_coordinator_->SetExiting(true)` → `island_coordinator_->OnExitBegin()`，后者清 `pending_open_`，拖出中置 `sync_guard_after_drag_out_`，否则 `guard_->SetEnabled(false)`）`DockHost` 虚函数薄转发（`library_service_` / `dock_actions_`）`RunApplication`。

**必须保持的约束**：
- 析构顺序：`screenshots_` 声明在 `clipboard_` 之前；`Shutdown` 先 `clipboard_.WaitStopped` 再 `screenshots_.WaitStopped`；模块 `unique_ptr` 在 `Shutdown` 停止回调源后显式 `reset()`
- `pin_drop_`：`alive` / `notify` / `results`，工作线程只触碰共享 `shared_ptr` 状态；`Shutdown` join 后置 `alive=false`、`notify=nullptr` 并清空 `results`
- `drag_move_queue_`：仅 `mutex` + `results` 队列，无 `alive`/`notify`，工作线程经 `shared_ptr` 自净；`Shutdown` 仅复位持有
- `Shutdown` 顺序逐条保持（调用模块钩子）：`environment_.Stop()` → 杀 5 个定时器与 WTS 注销 → `tray_controller_->Remove()` → `catalog_monitor_->DetachHooks()`（清 `g_foreground_host`/摘 `foreground_hook_`/清 `g_catalog_host` 原子/摘 catalog 钩子/杀 settle 计时）→ 统一 `RequestStop`：`island_coordinator_->RequestStop()`（含 `guard_->RequestStop()` 与 `DetachNotify()`）、`clipboard_.RequestStop()`、`screenshots_.RequestStop()`、`catalog_.RequestStop()`、`media_.RequestStop()`、`file_status_->RequestStop()`、`icon_service_->RequestStop()`、`dock_actions_->RequestStop()`、`library_service_->RequestStop()`（`pin_job_` 与 `drag_move_job_`）→ 2000ms 共享 deadline 依次等待（clipboard→screenshots→catalog→media→file_status→`icon_service_->JoinFor`→`dock_actions_->JoinFor`→`library_service_->JoinFor`→`island_coordinator_->JoinFor`）→ `library_service_->Flush()` → `icon_service_->Reset()` `dock_actions_->Reset()` `library_service_->ResetJobs()` → `library_service_->InvalidatePinDrop()` → `island_coordinator_->Reset()`（guard）→ `scene_controller_->StopProbe()` → 复位 dock/island/tooltip/menu/file_status → 显式 `reset()` 各模块 → `DestroyWindow(host_)` → `graphics_.Shutdown()` → `Log::Info`/`Log::Shutdown` → `CloseHandle(mutex_)` → `OleUninitialize()`
- WinEvent 回调不捕获 `this`；`HandleHostMessage` 的 `switch` 分支与消息常量逐条对照迁移；定时器 ID 不新增不改号
- 行数预算：App 保留部分估算 `Run` 152 + `Shutdown` 120 + `CreateUi` 66 + `HandleHostMessage` 约 176 + `OnPollTimer` 约 40 + `CreateHostWindow` 23 + `HostProc` 12 + `SetDockVisible` 21 + `RebuildDock` 9 + `SetAppearance` 16 + `BeginExit` 12 + `DockHost` 转发 50 + ctor/misc 30 ≈ 727（< 800）；`WM_SETTINGCHANGE`/`WM_DISPLAYCHANGE`/`WM_POWERBROADCAST`/`WM_WTSSESSION_CHANGE`/`WM_QUERYENDSESSION`/`WM_ENDSESSION` 分支体移入 `lifecycle_coordinator_` 与 `scene_controller_`，`PlayStartupEntrance` 的 `pending_open_` 结算移入 `island_coordinator_`

**迁移顺序**：`support/*` + `app_constants` + `tray_controller` → `catalog_monitor` → `icon_service` → `library_service` → `scene_controller` → `island_coordinator` → `dock_actions` → `lifecycle_coordinator` → 收敛 `HandleHostMessage` 路由。每步独立提交 + 构建 + ctest。

### 5.2 `IslandWindow`（16 cpp 约 5000 行 → 协调者 + 12 友元协作者）

协调者 `IslandWindow` 继续继承 `CompositedWindow`，独占全部数据成员（`island_window.h:319-535` 全部字段原样保留），保留公共门面、虚钩子、`OnFrame`、`OnTimer`、`OnMessage` 编排与各协作者对象。

**协作者（`src/ui/island/`，无状态友元方法组，构造时注入 `IslandWindow&`）**：

| 协作者 | 职责 | 承接的成员函数 |
| --- | --- | --- |
| `island_state_machine.h/.cpp` | 三态形变、入退场、自动隐藏、闲置看护、沉浸抑制与延迟展示边沿 | `ShowIsland` `HideIsland` `Expand` `Dismiss` `ResetToCompact` `SetState` `CanAutoHide` `TickIdleWatch` `SetDockHidden` `RevealFromTop` `UpdateTimelineTimer` `IsSurfaceActive` `SetImmersiveSuppressed` `SuspendForImmersive` `HardHide` `RegisterDeferredRestore` `ApplyDeferredPresentation` `RaiseAboveAll` `OnTimelineTimer` |
| `island_geometry.h/.cpp` | 几何应用、布局查询、滚动钳制、表面容量包络 | `ApplyGeometry` `ApplyEnvironmentGeometry` `CurrentLayout` `MaxScrollFor` `GridScrollStep` `FileIconPixelSize` `ClampScrolls` `ScrollValue` `ScrollTarget` `DesiredSurfaceCapacity` |
| `island_input.h/.cpp` | 命中、按下释放、悬停审计、滚动拖动、光标与捕获 | `ResolveHit` `ExpandedSurfaceContains` `HasPeekContent` `IsPressed` `HitTest` `IsInteractive` `IsBlocked` `OverrideCursor` `DefersRender` `UpdateCursorHover` `StartHoverAudit` `StopHoverAudit` `ArmPeekLeaveIfPointerOutside` `BeginPress` `CancelPress` `CancelSeek` `BeginScrollDrag` `UpdateScrollDrag` `EndScrollDrag` `OnLeftButtonDown` `OnLeftButtonUp` `OnMouseMove` `OnMouseLeave` `OnMouseWheel` `OnRightClick` `OnCaptureChanged` `ClearInteraction` `OnHoverEnterTimer` `OnHoverLeaveTimer` `OnHoverAuditTimer` |
| `island_renderer.h/.cpp` | 壳层/胶囊/速览/提示/展开/空态与控件绘制（688 行）；只读协调者状态；`Draw` 中的轮播字段读写全部经 `owner_.marquee_` 方法完成（`RegisterFrameRequest` 接收标题/测宽/接管裁决并返回条带是否接管，`Draw` 只消费返回值，不直接写 `marquee_*` 字段） | `Draw` `DrawState` `DrawShell` `IsPeekLadder` `PeekFormT` `DrawPeekMorph` `DrawSignal` `DrawSignalTextOverlay` `DrawSignalSnapshot` `DrawExpanded` `DrawHeader` `DrawToast` `DrawEmptyMedia` `DrawPlayGlyph` `DrawSkipGlyph`；显式包含 `ui/core/theme/theme.h`（`kAppName`） |
| `island_content_renderer.h/.cpp` | 剪贴板/截图/文件/媒体列表绘制（475 行） | `DrawClipboard` `DrawScreenshots` `DrawFiles` `DrawFileIcon` `DrawMedia` `DrawArtworkNote` |
| `island_marquee.h/.cpp` | 合成器条带轮播：请求、栅格缓存、轮询、冻结补偿与退避重建触发 | `MarqueeStripStable` `ApplyMarqueeStrip` `UpdateMarqueePoll` `StopMarqueePoll` `DrawCompositorLayers` `CompensateMarqueeFreeze` `OnStripPollTimer` `RegisterFrameRequest`（`Draw` 中的轮播请求登记移入此处） |
| `island_signal_presenter.h/.cpp` | 复制/截图紧凑提示状态机、相位、截止、交接、退出 | `SetQuitting` `SignalCoversResidentContent` `SignalActiveInputAt` `TriggerSignalGesture` `OnCaptureNotices` `EnqueueSignal` `PumpSignal` `BeginEntering` `ResumeFromExit` `BeginExit` `FinishSignal` `AdvanceSignalFrame` `AdvanceSignalDeadline` `CancelActiveSignal` `ClearSignal` `NextSignalDeadline` |
| `island_feedback.h/.cpp` | toast、复制反馈、统一反馈定时器、乐观播放与待定跳转辅助 | `ShowToast` `ClearToast` `ToastAlpha` `StartFeedbackTimer` `ArmFeedbackTimer` `OnCopyCompleted` `OnFeedbackTimer` |
| `island_content_controller.h/.cpp` | 列表页签、条目动作、数据变更接入、媒体展示值、文件图标与状态轮询、拖出期刷新闸门 | `HandleTab` `ItemCountFor` `ClearList` `HandleClipboardClick` `HandleScreenshotCopy` `RemoveClipboardEntry` `RemoveScreenshotEntry` `ActivateHit` `OnMediaChanged` `OnClipboardChanged` `OnScreenshotsChanged` `OnStagingChanged` `OnImagesReady` `OnFileStatusChanged` `SetAppearance` `SetSceneSample` `ApplyRoleTokens` `OnThemeApplied` `RefreshUnlessDragOut` `RequestFileIcons` `PollFileStatus` `MediaNow` `MediaPresent` `DisplayPlaying` `DisplayDuration` `DisplayPosition` `SyncArtworkSpan` `OnFilePollTimer` |
| `island_drop_controller.h/.cpp` | OLE 拖入目标与拖出会话；`IslandDropTarget` 定义在本 cpp，持有 `IslandDropController&` 与 `IslandWindow&`，经 `DragOutActive()`/`ImmersiveSuppressed()` 公开查询与协作者友元访问 | `EnsureDropTarget` `ReleaseDropTarget` `ExternalDragEnter/Over/Leave/Drop` `RestoreTabAfterDrag` `TryBeginDragOut` `NotifyMoveFinalized` |
| `island_click_away_monitor.h/.cpp` | 点击空白关闭（全局钩子 + 轮询兜底） | `ScreenPointInside` `ClickAwayGestureBusy` `ArmClickAway` `DisarmClickAway` `OnClickAwayEvent` `PollClickAway` `OnMessage` `OnClickAwayTimer` `NotifyDragSeen` `NotifyMenuGesture` |
| `island_menu_controller.h/.cpp` | 右键菜单挂接、打开/关闭、命令应用 | `AttachMenu` `ContextMenuOpen` `CloseContextMenu` `OpenContextMenu` `ApplyMenuCommand` |

协调者保留：`IslandWindow` 构造/析构 `CreateInstance` `SetActions` `OnFrame`（汇总调用：状态机推进、输入/悬停、反馈定时、信号推进）`OnTimer`（按 timer ID 分派到 `input_` / `click_away_` / `state_machine_` / `feedback_` / `content_controller_` / `marquee_`）`OnMessage`（转 `click_away_`）`OnDpiChanged`/`OnDisplayChange`/`OnSettingChange`（转状态机/几何）`UsesCompositorSurface` 与 `DrawCompositorLayers`（转绘制/轮播轮询）以及其余虚钩子转发。

**公开面基线（逐项保持，不新增）**：`CreateInstance` `SetActions` `AttachMenu` `ShowIsland` `HideIsland(float)` `SetQuitting` `Expand` `SetImmersiveSuppressed` `ImmersiveSuppressed` `DragOutActive` `RegisterDeferredRestore` `HardHide` `SetAppearance` `SetSceneSample` `OnMediaChanged` `OnClipboardChanged` `OnCopyCompleted` `OnScreenshotsChanged` `OnStagingChanged` `OnImagesReady` `OnFileStatusChanged` `NotifyMoveFinalized` `TickIdleWatch` `ApplyEnvironmentGeometry` `ExternalDragEnter/Over/Leave/Drop`；`IslandActions` 八项回调签名不变。

**必须保持的不变量**：timer ID 0x4951–0x4958 与基类 0x7FA0/0x7FA1 单点归属、`OnTimer` 分派表逐分支对照；拖出模态期 `OnFrame` 返回 false、`OnTimer` 仅放行 `kClickAwayTimer`、`DefersRender` 为真；单反馈定时器按最近截止统一布防；`CompensateMarqueeFreeze` 归轮播协作者；`draw` 不再直接写轮播字段（经 `marquee_.RegisterFrameRequest`）。

**行数预算**：协调者 `island_window.cpp` 约 650（961 − 迁出几何/状态机/内容/反馈方法 + `OnFrame` 223 + `OnTimer` 160）；协作者：状态机约 775、输入约 670、绘制 688、内容绘制 475、轮播约 236、信号约 456、反馈约 150、内容控制约 540、拖放 323、点击空白 168、菜单 178，均 < 800。

**迁移顺序（每步独立提交 + 构建 + ctest）**：① 几何 → ② 点击空白 → ③ 菜单 → ④ 信号呈现 → ⑤ 轮播 → ⑥ 拖放 → ⑦ 反馈 → ⑧ 内容控制 → ⑨ 输入 → ⑩ 绘制/内容绘制 → ⑪ 状态机。协作者均在构造时初始化，顺序不引入接口依赖；每步只搬函数体与 `friend` 声明。

### 5.3 `DockWindow`（4 cpp 约 1650 行 → 协调者 + 7 友元协作者）

协调者 `DockWindow` 独占全部数据成员（`dock_window.h:154-230` 原样保留），保留公共门面、虚钩子、`OnFrame`、`OnTimer`、`SetModel` 与模型同步编排。

| 协作者（`src/ui/taskbar/dock/`） | 职责 | 承接的成员函数 |
| --- | --- | --- |
| `dock_renderer.h/.cpp` | 全部绘制（只读协调者状态） | `Draw` `DrawGlass` `DrawBrand` `DrawCells` `DrawEmptyHint` `DrawDropIndicator` `DrawFloatingIcon` `DrawAppIcon` |
| `dock_animator.h/.cpp` | 帧推进：放大、指示、重排位移、徽记、入场/退场、宽度、启动跳动 | `UpdateMagnify` `UpdateIndicators` `UpdateReorderShifts` |
| `dock_input_controller.h/.cpp` | 命中、悬停、按下、滚动、拖放排序、捕获 | `HitTest` `IsInteractive` `UpdateHoverFromPoint` `OnMouseMove` `OnMouseLeave` `OnLeftButtonDown` `OnLeftButtonUp` `OnRightClick` `OnCaptureChanged` `StartReorder` `UpdateReorder` `ScrollDockBy` `OnMouseWheel` `FinishReorder` `ApplySettleOffsets` `ReleasedOutside` `CancelInteraction` |
| `dock_preview_coordinator.h/.cpp` | 预览会话编排与回调转发 | `CellForModel` `PreviewAnchor` `ShowHoverContent` `DismissPreview` `NotifyPreviewHover` `NotifyPreviewModel` `ReanchorPreview` `OnPreviewHidden` `OnPreviewActivate` `OnPreviewClose` `OnPreviewContext` |
| `dock_menu_controller.h/.cpp` | 右键菜单构建与命令发出 | `OpenMenuForApp` `AttachMenu` |
| `dock_tooltip_controller.h/.cpp` | 名称提示定时与显隐 | `AttachTooltip` `ArmTooltipTimer` `DisarmTooltipTimer` `ShowTooltipForHover` `HideTooltip` `OnHoverTimer` |
| `dock_drop_controller.h/.cpp` | 外部 OLE 拖放目标（`DockDropTarget` 仅调用公开 `ExternalDrag*`，删除 friend 声明） | `ExternalDragEnter` `ExternalDragOver` `ExternalDragLeave` `ExternalDrop` |

协调者保留：`DockWindow` 构造/析构 `CreateInstance` `SetModel` `FindModelIndexByKey` `SetAppearance` `SetSceneSample` `ProbePaused` `OnThemeApplied` `DpiScale` `MaxWidthDip` `Reposition` `DesiredSurfaceCapacity` `ApplyWindowBounds` `ApplyEnvironmentGeometry` `RefreshHoverFromCursor` `SendToDesktopLayer` `ApplyForegroundActive` `RefreshActiveFromForeground` `OnForegroundChanged` `ShowAnimated` `HideAnimated` `OnFrame`（调用 `animator_` 与 `logo_motion_`）`OnTimer`（`kHoverTimer` 转 `preview_`/`tooltip_` 入口，逐分支对照）`OnDpiChanged` `OnDisplayChange` `OnSettingChange` `AppAt` `PinnedIndexOf` `IconScreenRect` 与虚钩子转发。`AttachMenu/AttachTooltip` 由头内联改为协调者成员函数（公开签名不变，内部转调协作者）。

**公开面基线**：`CreateInstance` `SetModel` `SetAppearance` `SetSceneSample` `ProbePaused` `AttachMenu` `AttachTooltip` `Reposition` `ApplyEnvironmentGeometry` `ShowAnimated` `HideAnimated` `OnForegroundChanged` `ExternalDragEnter/Over/Leave/Drop`；`DockHost` 9 个虚回调语义不变。

**必须保持的时序不变量**：`FinishReorder` 的 `DockUnpin` 分支先清空 `settle_from_` 再调用 `host_.DockUnpin`（`dock_window_input.cpp:315-322`）；`DockMovePinned` 分支保留 `settle_from_` 并同步回调 `host_.DockMovePinned` → App `RebuildDock` → `SetModel` 同步重入消费 `settle_from_` 生成 `shifts_`（`dock_window.cpp:368,337-356`）→ 返回 `FinishReorder` 继续；该同步重入链与消费顺序逐行保持。`kHoverTimer`（0x4451）分派不变。

**行数预算**：协调者 `dock_window.cpp` 约 490；协作者：绘制 211、动画约 150、输入 349、预览 102、菜单约 60、提示约 80、外部拖放约 100，均 < 800。

**迁移顺序**：绘制 → 动画 → 输入 → 预览 → 菜单 → 提示 → 外部拖放（每步独立提交 + 构建 + ctest）。

### 5.4 预警文件书面豁免（按 3.8.3：行数超限但本次无安全接缝，不机械拆分，仅禁止新增职责）

```
结构豁免 01
- 文件/目录：src/ui/core/render/painter.cpp（920 有效行）
- 命中指标：有效代码行 ≥ 800（预警）
- 本次新增职责：无（仅随目录移动）
- 不拆分理由：帧绑定绘制器单类高内聚，按功能切文件只会复制绘制状态，无真实接缝
- 风险与触发条件：新增绘制职责时触发复审
- 到期或复审条件：下一次向该文件新增职责的变更
- 决策人：项目所有者（用户）

结构豁免 02
- 文件/目录：src/ui/core/window/composited_window.cpp（881 有效行）
- 命中指标：有效代码行 ≥ 800（预警）
- 本次新增职责：无（仅随目录移动）
- 不拆分理由：窗口基类生命周期/消息/渲染编排同属一个状态机，且已按 animation/device 分文件；拆分会改变基类成员布局与虚钩子调用时序，风险高于收益
- 风险与触发条件：基类继续增长或新增子系统时触发复审
- 到期或复审条件：下一次需要向该文件新增职责的变更
- 决策人：项目所有者（用户）

结构豁免 03
- 文件/目录：src/platform/clipboard/clipboard_history.cpp（828 有效行）
- 命中指标：有效代码行 ≥ 800（预警）
- 本次新增职责：无（仅随目录移动）
- 不拆分理由：剪贴板捕获管线共享同一 Impl 状态与锁，无安全接缝；机械拆文件不降低耦合
- 风险与触发条件：新增捕获格式或持久化职责时触发复审
- 到期或复审条件：下一次向该文件新增职责的变更
- 决策人：项目所有者（用户）

结构豁免 04
- 文件/目录：src/platform/capture/screenshot_store.cpp（823 有效行）
- 命中指标：有效代码行 ≥ 800（预警）
- 本次新增职责：无（仅随目录移动）
- 不拆分理由：截图库入库/去重/索引/回写共享同一状态机，无安全接缝
- 风险与触发条件：新增来源通道或索引职责时触发复审
- 到期或复审条件：下一次向该文件新增职责的变更
- 决策人：项目所有者（用户）
```

`src/tests/tests.cpp`（1985 有效行）属测试文件，不参与行数阈值；阶段 4 可选按领域机械拆分，断言不变。

---

## 6. 分阶段执行计划与门禁

每阶段开始前工作区必须干净（有基线提交）；每次移动用 `git mv`；每阶段结束必须通过对应判据后才进入下一阶段。

### Phase 0 基线固化

1. 记录基线：`GlasswingTests` 输出（`checks` 数、`failures=0`）、生产 `.cpp` 清单（87 个）、全部既有头文件公开区声明集合摘要，写入 `docs/structure-governance-baseline.md`（入版本库，避免 `-Clean` 丢失）
2. 处理工作区未提交改动（见第 8 节待决项）后建立基线提交
3. 验证：`cmake --build build --config Release` + `& .\build\Release\GlasswingTests.exe`（`failures=0`）

### Phase 1 契约下沉 + 门禁 + 层目标（9 个目标）

1. 新建 `src/base/`，移入 `image` `messages` `log` `win_util`，新建 `window_classes.h` 并从 `theme.h` 删除 212–218 行
2. 按 3.3 节映射重写 include（四组共享头 + 9 文件补 `window_classes.h` + 删除 `single_instance.cpp` 死 include）
3. 新增 `cmake/layer_gate.cmake`（仅函数）、`cmake/gate_negative.cmake`、`cmake/gate_fixtures/violation/`；`CMakeLists.txt` 改为 9 个目标：`gw_base`(0) → `gw_platform`(1) → `gw_ui_core`(2) → `gw_ui_taskbar`(3) → `gw_ui_island`(4) → `gw_shell`(5) → `gw_app`(6) → `Glasswing`(7) → `GlasswingTests`(8)；依赖按 3.1 合并（`gw_ui_taskbar` 依赖 `gw_base gw_platform gw_ui_core`；`gw_ui_island` 依赖 `gw_base gw_platform gw_ui_core gw_ui_taskbar`；`gw_app` 依赖全部下层）
4. `GlasswingTests` 改为链接层库，删除 35 个生产源；`gw_base` 解析并 `PUBLIC` 暴露 cppwinrt 路径（失败即 `FATAL_ERROR`）
5. 验证：A1（门禁扫描 172 文件）A2（自测 + ctest 负例）A3 A4 A5 A6

### Phase 2 目录治理与目标细化（27 个目标）

1. `platform` 顶层 64 文件按 11 域 `git mv`；`ui/core` 38 文件按 6 域移动；`ui/taskbar` 拆出 `ui/overlay` 并按 `model/preview/dock` 分组
2. 脚本重写 include 与 `CMakeLists.txt` 目标定义；替换为第 3.1 节 27 个目标与显式 `DEPS`
3. 同步更新 `docs/` 中失效文件路径引用（约 109 处，机械替换）
4. 验证：A1 A2 A3 A4 A6 A7

### Phase 3 god class 与超载文件拆分（按子阶段独立验收，每步独立提交）

- **3a `app.cpp`**：按 5.1 节顺序迁移；每步构建 + ctest；静态核对：模块 include 依赖矩阵（模块不得 include 其他模块头，只允许 `support/`、下层库与 `app.h`）、`Shutdown` 停止顺序逐行对照、消息 `switch` 分支逐条对照、lambda 捕获对象与成员声明/构造顺序、定时器 ID grep、`pin_drop_`/`drag_move_queue_` 跨线程纪律、App 保留函数有效行统计
- **3b `IslandWindow`**：按 5.2 节顺序 ①–⑪；每步构建 + ctest；静态核对：公开区声明 diff、虚钩子转发清单、`OnTimer` 分派表逐分支、`friend` 清单与协作者访问点、状态字段访问点 diff（搬迁前后同字段读写方一致）、各协作者有效行
- **3c `DockWindow`**：按 5.3 节顺序；每步构建 + ctest；静态核对：公开区 diff、`DockHost` 回调时序、`FinishReorder`→`SetModel` 重入链与 `settle_from_` 清空/消费顺序、`kHoverTimer` 分派、`DockDropTarget` friend 移除后的编译与调用点、状态字段访问点 diff
- 每子阶段结束执行 A1–A4、A6、A8，并产出「归一化函数体 diff 摘要」（被搬迁函数仅允许访问路径/签名变化，函数体语句顺序不变；发现任何语句变化即回退该步）

### Phase 4 收尾与回归

1. 为拆分出的纯逻辑补不变量测试（不启动 GUI）：`app` 层图标 30 秒冷却与 pending 去重、`pin_drop_`/`drag_move_queue_` 状态机、场景样本归约、可见性决策表；`island` 状态机转移表、点击空白事件序列、单反馈定时器仲裁、悬停审计；`dock` 排序插入线与命中边界；`platform` `JobQueue`、`IconCache` 冷却、`HoverFade`、`IsDeviceLostResult`
2. 可选：`tests.cpp` 按领域机械拆分（断言不变）
3. 结构指标复测（目录文件数、有效行、公开面、门禁负例）；同步 `docs/` 中描述旧类结构的章节
4. 最终回归：配置 + Release 构建 + `GlasswingTests` + ctest + 门禁自测 + `build-installer.ps1` 路径核对

### 回滚

- 每阶段与阶段 3 每步独立提交；回滚 = 恢复该提交前状态（纯源码与 CMake 改动，无数据、无配置、无注册表副作用），回滚后重跑 A1–A4/A8
- `build/` 非版本控制：回滚后若 CMake 目标结构变化，需删除 `build/CMakeCache.txt`（或清空 `build/`）重新配置，避免残留目标缓存
- 基线摘要 `docs/structure-governance-baseline.md` 入库，`-Clean` 不影响复核

---

## 7. 风险清单与缓解

| 风险 | 触发条件 | 缓解 |
| --- | --- | --- |
| include 重写遗漏或误改 | 脚本未覆盖新文件/行内注释 | 显式逐文件映射表 + 未匹配清单中止；门禁 `unresolved`/`non-root include` 在配置期报错；构建兜底 |
| 目标依赖遗漏导致链接失败 | 依赖表与真实 include 不一致 | 门禁按 include 反查依赖闭包；`DEPS` 与 `target_link_libraries` 同源；`SYS_COMMON`/`SYS_ALL` 兜底 |
| 新增文件未编入目标 | 显式源清单遗漏 | 目标按 `GLOB_RECURSE CONFIGURE_DEPENDS` 自动收集目录下全部 `.cpp`；门禁校验归属 |
| 静态库链接顺序 | 目标数量多 | 全部 `PUBLIC` 依赖由 CMake 拓扑排序；DAG 已验证无环 |
| cppwinrt 路径未生效 | 注册表解析为空（当前环境实际为空） | 配置期回退遍历 SDK `Include/*/cppwinrt/winrt/base.h` 并 `PUBLIC` 暴露，找不到即 `FATAL_ERROR`；A3 核对 `Glasswing.vcxproj` 的 `AdditionalIncludeDirectories` |
| 资源/清单/版本未进 PE | `.rc` 或 `OBJECT_DEPENDS` 配置错误 | `.rc` 只挂 `Glasswing` exe；保留 `VS_DPI_AWARE`、`WIN32`、`configure_file` 位置与二进制目录 include；A3 检查 exe 产出 |
| 安装脚本路径变化 | 输出目录改变 | 不设置 `CMAKE_RUNTIME_OUTPUT_DIRECTORY`；保持 `build/Release/Glasswing.exe`；A9 核对 |
| 门禁恒过或误报 | 自测样本不被扫描 / `WILL_FAIL` 只看退出码 | 扫描函数参数化到样本根；自测断言规则码与条数；ctest 负例用 `PASS_REGULAR_EXPRESSION` 且脚本内部断言扫描失败 |
| 窗口类名常量迁移遗漏引用 | 仍依赖 `theme.h` 传递包含 | 9 个文件逐一显式包含 `base/window_classes.h`；`theme.h` 删除常量后编译兜底；`kAppName` 在 renderer 显式包含 `theme.h` |
| god class 拆分行为漂移 | 搬移中改写逻辑或调整调用顺序 | 友元方法组只搬函数体、不迁字段；归一化函数体 diff 核对；公开面逐项核对；状态字段访问点 diff；纯逻辑补单测 |
| 跨模块接线成环 | 模块互相调用 | 模块只依赖 App 注入的服务/回调，跨模块由 App 编排；`IslandCoordinator` 经 `ScenePort`、`SceneController` 经 guard 查询回调，均由 App 实现 |
| 测试临时目录残留 | 测试崩溃遗留 `GlasswingTests-<PID>` | 保持现有 `TempRoot` 语义；阶段 4 可选加随机后缀 |
| 未提交工作区改动丢失 | 治理前直接移动文件 | Phase 0 先确认并建立基线提交（待决项） |
| 拆分期间并行功能改动冲突 | 治理与功能开发并行 | 治理在独立分支/冻结功能提交（待决项） |

### 验证边界（诚实声明）

- 允许且执行的验证：CMake 配置（含门禁、自测与负例）、Release 构建（零错误零警告）、`GlasswingTests` 与 `ctest`、公开面声明审计、归一化函数体 diff、状态字段访问点 diff、目录/有效行指标统计、`scripts/build-installer.ps1` 路径与产物核对
- 不执行：启动 `Glasswing.exe`、GUI 交互、截图对比、实机安装（用户约束：禁止实机测试）
- 因此阶段 3 的窗口类拆分以「机械搬迁 + 公开面不变 + 调用顺序静态对照 + 纯逻辑单测」作为等价证据，不宣称已完成运行时验证

---

## 8. 待决事项

| 事项 | 默认建议 | 风险 |
| --- | --- | --- |
| 当前工作区 14 个修改 + 8 个未跟踪文件（含本方案文档与新合成条带实现），治理前如何处理 | 先由你确认一次基线提交（含未跟踪文件）后再开始 Phase 1，保证每阶段可独立回滚 | 若不提交直接治理，回滚只能靠手工备份，风险升高 |
| 是否批准按本方案进入执行，以及执行范围 | 全量执行 Phase 0–4（阶段 3 三个子阶段各自验收）；若希望最小风险，可先执行 Phase 1–2，阶段 3 单独再确认 | 仅做 Phase 1–2 已解决分层、目录、门禁与测试重编；god class 拆分留待单独决策 |
| 是否接受「阶段 3 无运行时验证，仅静态等价 + 单测」的验收方式 | 接受，并在阶段 3 每步产出静态审计摘要供确认 | 不接受则阶段 3 无法在禁止实机测试的约束下推进 |
| 公开面基线由谁确认、豁免项是否接受 | 由我导出基线摘要写入 `docs/structure-governance-baseline.md`，你确认 `theme.h` 7 个常量迁移、4 项结构豁免与友元方法组拆分模型 | 不确认基线则 A6/A8 无判定依据 |
| `docs/` 历史设计文档 109 处旧路径是否同步改写 | 同步机械改写，保持路径可追溯；阶段 4 同步描述旧类结构的章节 | 仅影响文档文本，不影响代码 |
| 拆分期间是否冻结并行功能提交 | 治理在独立分支执行，期间不合入功能改动 | 并行改动会制造合并冲突与行为对照噪声 |
