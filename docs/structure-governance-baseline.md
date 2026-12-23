# Glasswing 结构治理基线

> Phase 0 记录，后续阶段验收以此为对照。基线源码备份位于 `%TEMP%\Glasswing-PreGovernance-*`（不入库）。

## 构建与测试

- 构建命令：`cmake --build build --config Release`（VS 18 2026 / x64 / Release）→ 成功
- 测试命令：`.\build\Release\GlasswingTests.exe` → 当前基线 `checks=2863 failures=0`（2026-12-24 阶段 3 完成后实测；阶段 2 为 2759，阶段 1 为 2136，T1.4 为 2122，T1.3 为 2093，T1.2 为 2057，T1.1 为 2037，immersive 测试重构前为 2116，Phase 0 历史值 1850），退出码 0
- 验收：`checks` 不得低于 `docs/test-baseline.txt` 记录值

## 源码规模

- `src` 下 `.cpp/.h` 共 171 文件，32,714 有效行（去空行、去纯 `//` 注释）
- `.cpp` 共 92 个：生产 87 个（含 `src/main.cpp`）+ 测试 5 个
- 头文件 79 个
- 公开声明基线快照：`build/structure-baseline/public-declarations.txt`（79 头 / 3,146 行，SHA256 `16514F6F95287407CAFFEB02D5DB2676DA6B57686256E7908F6A5BCBDA8EA5EC`）

## 公开面基线口径（A6）

- 仅统计既有头文件的 public/protected 区声明（命名空间级函数/结构体/类/常量、类 public/protected 方法签名与数据成员、枚举值），与文件路径无关
- private 成员、私有方法、治理新增的协作者/模块/support 头文件不计入
- 已登记迁移项：`ui/core/theme.h` 7 个窗口类名常量（`kDockClass` `kIslandClass` `kTooltipClass` `kMenuClass` `kPreviewClass` `kPreviewThumbClass` `kHostClass`）迁至 `base/window_classes.h`，限定名不变

## 豁免项（用户已确认）

- `src/ui/core/render/painter.cpp`（920 有效行，预警）
- `src/ui/core/window/composited_window.cpp`（881 有效行，预警）
- `src/platform/clipboard/clipboard_history.cpp`（828 有效行，预警）
- `src/platform/capture/screenshot_store.cpp`（823 有效行，预警）
- `src/tests/tests.cpp`（1985 有效行，测试文件不参与行数阈值）

## 验收方式确认（用户已确认）

- 阶段 3 不做 GUI 实机运行，以机械搬迁 + 构建零警告 + 单测 + 公开面/函数体静态审计作为行为等价证据
- 工作区未提交改动不建立基线提交，直接治理；回滚依赖 `%TEMP%` 备份

## 阶段 3 完成后状态（2026-12-24）

- Island / Dock / App 友元计数均为 0；协作者改为构造注入状态域 + 宿主端口 + 平台服务
- 新增状态域：`ui/island/island_state.h`（11 域）、`ui/taskbar/dock/dock_state.h`（5 域）
- 新增端口：`ui/island/island_host.h`、`ui/taskbar/dock/dock_view_port.h`、`app/host_services.h`
- 延迟边沿统一为 `DeferredQueue`；任务栏宿主动作统一为 `DockCommandQueue` + `DrainCommands`
- 公开面基线解析器修正：`class X;` 前置声明不再被当作类定义；基线以 HEAD 源码重新生成（2147 条记录），阶段 1-3 变更按文件登记在 `docs/public-surface-whitelist.txt`
- 阶段 3 审计记录：`docs/phase3-island-dock-audit.md`

## 阶段 4 完成后状态（2026-12-24）

- 全量 `/W4 /WX` + `external:W0`，clean 构建零警告；负例注入 `C4101` 触发 `C2220`
- 测试基线 `checks=2965`；L2/L3 补齐、恒真断言清理、8 条定点变异记录
- 日志 8MB×5 轮转、崩溃转储与 200 条环形缓冲；README 行为逐句对照
- 静态门禁新增手写 `extern` 与 `[=]` 裸捕获规则，`metrics` 进入 ctest；真实扫描 262 文件
- 阶段 4 审计记录：`docs/phase4-quality-audit.md`；变异记录：`docs/phase4-mutation-record.md`；README 对照：`docs/phase4-readme-a14.md`
