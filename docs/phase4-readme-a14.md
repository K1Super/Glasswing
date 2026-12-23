# A14：README 行为对照表（T4.4）

> 规则：README 中每条用户可观察行为必须对应实现位置或单测名；无对应即删除。
> 本表按 README 出现顺序逐句核对；已删除的原始句子列在最后一节。

## 正文与功能

| README 句子 | 实现位置或单测名 | 结论 |
| --- | --- | --- |
| 主显示器底部的悬浮任务栏 | `src/base/win_util.cpp:133` `GetPrimaryMonitorRect`；`src/ui/taskbar/dock/dock_window.cpp:617-633` 工作区底部居中定位 | 一致 |
| 屏幕顶部中央的灵动岛 | `src/ui/island/island_layout.cpp` 顶部锚点布局；`src/tests/tests.cpp` `TestIslandLayout` | 一致 |
| 不接管或替换系统任务栏 | 全仓静态检索无 `SetShellWindow`/任务栏替换；托盘仅 `Shell_NotifyIcon` | 一致 |
| 固定应用与运行中应用合并排列 | `src/ui/taskbar/dock/dock_state.cpp` `ClassifyDockModelChange`；`src/tests/tests.cpp` `TestDockModel` | 一致 |
| 固定项保持用户顺序，未固定应用自动追加 | `src/ui/taskbar/model/dock_model.cpp` 模型排序；`TestDockModel` | 一致 |
| 拖入 `.exe`、`.lnk`、`.url` 固定 | `src/ui/taskbar/dock/dock_window.cpp:68` 扩展名白名单；`TestFileDropDataObject`/`TestDropFilesBuffer` | 一致 |
| 按住图标拖动调整固定项顺序 | `src/ui/taskbar/dock/dock_window.h:44` `DockMovePinned`；`dock_window.cpp:481` `PinnedInsertionIndex`；`TestDockLayout` 插入位往返 | 一致 |
| 悬停时整排图标按光标距离形成连续放大波 | `src/ui/taskbar/dock/dock_animator.cpp:13-53` `UpdateMagnify`；`dock_state.h:100` `magnify_` | 一致（动画路径，非纯函数用例） |
| 显示应用名称提示 | `src/ui/taskbar/dock/dock_tooltip_controller.cpp` 悬停提示 | 一致 |
| 固定项过多时压缩间距与图标尺寸 | `src/ui/taskbar/dock/dock_layout.cpp` 溢出压缩；`src/tests/tests.cpp` `TestDockLayoutOverflow` | 一致 |
| 前台切换后运行指示平滑过渡 | `src/ui/taskbar/dock/dock_indicator.*`；`src/tests/tests.cpp` `TestDockIndicator` | 一致 |
| 右键菜单切换多窗口、固定/取消固定、新建窗口、在资源管理器中显示、关闭窗口 | `src/ui/taskbar/dock/dock_menu_controller.cpp:36-76` 菜单项；`dock_window.h:40-44` 宿主端口 | 一致 |
| 胶囊/速览/面板三态连续形变 | `src/ui/island/island_state_machine.cpp`；`test-island-state`（`src/tests/island_state_tests.cpp`） | 一致 |
| 胶囊有媒体时展示封面、曲目与播放态 | `src/ui/island/island_layout.cpp` `ComputePeekMediaLayout`；`TestIslandLayout` | 一致 |
| 无媒体时胶囊展示品牌徽记 | `src/ui/island/island_layout.cpp` 常驻媒体条空态；`TestLogoMotion` 徽记运动 | 一致 |
| 速览展示封面、曲目、播放控制与进度线 | `TestIslandLayout` 速览媒体条；`ComputePeekMediaLayout` | 一致 |
| 面板含媒体、剪贴板、截图、文件暂存四个页签 | `src/ui/island/island_layout.h:18-20` `IslandTab`/`kIslandTabCount`；`TestIslandLayout` 四页签布局 | 一致 |
| 截图自动收集并按时间保存，点击回填，可打开、定位、移除或清空 | `src/platform/capture/screenshot_store.*`；岛内容控制器截图页签动作；`TestScreenshotStoreIndexLifecycle`/`TestScreenshotStoreReclaim` | 一致 |
| 播放中胶囊常驻展示 | `src/ui/island/island_layout.cpp:393-396` `reset_idle`；`TestIdleHideDecision` | 一致 |
| 长标题横向循环滚动 | `src/tests/tests.cpp` `TestMarqueeStrip`；`ui/island/island_marquee.*` | 一致 |
| 面板内播放/暂停、上一首/下一首、拖拽进度 | `ui/island/island_input.cpp` 播放与 seek 分支；`TestIslandInteractions` `PeekPlay`/`Play` 命中 | 一致 |
| 剪贴板保留最近 50 条 | `src/platform/clipboard/clipboard_history.cpp:34` `kMaxEntries = 50`；`Prune` | 一致 |
| 点击回填剪贴板条目 | `ClipboardHistory::Copy`（`clipboard_history.cpp`）写回并投递 `ClipCopyResult` | 一致 |
| 清空即时执行并提示结果 | `ClipboardHistory::Clear`；`src/tests/tests.cpp` `TestClipboardHistoryLifecycle`（清空后集合为空、修订号前进） | 一致 |
| 文件暂存可打开、定位、移除或清空 | `src/platform/storage/staging_store.cpp`；`src/tests/tests.cpp` `TestStagingStore`/`TestFileGrid` | 一致 |
| 文件暂存只记录路径，不复制文件内容 | `StagingStore::Add(const std::wstring& path)`（`staging_store.cpp:72-82`）只保存路径字符串 | 一致 |
| 面板滚动带衰减惯性 | `src/ui/island/island_window.cpp:334-341` 速度指数衰减 | 一致 |
| 切换页签各自保留滚动位置 | `src/ui/island/island_state.h:198` `scroll_[kIslandTabCount]` | 一致 |
| 点击面板外区域收起 | `src/tests/tests.cpp` `TestIslandClickAway`/`TestIslandDismissSurfaceProperty` | 一致 |
| 闲置 5 秒收进屏幕顶端 | `src/ui/island/island_timers.h:63` `kAutoHideMs = 5000`；`TestIdleHideDecision` | 一致 |
| 指针触到边缘即恢复 | `src/ui/island/island_input.cpp` 边缘恢复分支；`TestIdleHideDecision` 收起态判定 | 一致 |
| 展开面板期间从不隐藏 | `src/ui/island/island_layout.cpp` `EvaluateIdleHide` 面板展开早退（`can_auto_hide=false`）；`TestIdleHideDecision` | 一致 |
| 播放期间不自动收起，暂停后重新计时 | `src/ui/island/island_layout.cpp:393-407`；`TestIdleHideDecision` “播放中永不自动收起并复位闲置期” | 一致 |

## 系统适配

| README 句子 | 实现位置或单测名 | 结论 |
| --- | --- | --- |
| 跟随系统深色与浅色 | `src/ui/core/theme/theme.cpp:413` 读取 `AppsUseLightTheme`；`TestThemeBaseline`/`TestThemeTransition` | 一致 |
| 主题变化重建色板并重绘 | `ui/core/theme/theme_transition.*`；`TestThemeTransition` | 一致 |
| Per-Monitor V2 DPI 感知 | `src/app/app.cpp:105` `SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2)` | 一致 |
| 按主显示器工作区定位 | `src/platform/desktop/shell_environment.cpp:36` 主显示器工作区；`dock_window.cpp:378-383` | 一致 |
| 系统任务栏占用工作区时自动避让 | `src/base/win_util.cpp:225` `GetAutoHideTaskbar`；`shell_environment.cpp:48`；`dock_window.cpp:617-633` 使用 `env.work` | 一致 |
| 单实例运行，重复启动唤起已有实例 | `src/shell/single_instance.cpp`；`src/tests/tests.cpp` `TestStartupSmoke`（`--quit` 无实例返回 0） | 一致 |
| 托盘菜单显示/隐藏任务栏与灵动岛 | `src/app/tray_controller.cpp:143-146`；`app.cpp:664-667` | 一致 |
| 托盘菜单切换主题 | `src/app/tray_controller.cpp:151-170` | 一致 |
| 托盘菜单开关开机自启、退出 | `src/app/tray_controller.cpp:173-176`；`app.cpp:678-683` | 一致 |
| 开机自启写入当前用户登录启动项 | `src/platform/shell/autostart.cpp:15,127` `HKCU\...\Run`；`installer/Glasswing.iss:62` | 一致 |

## 安装、数据与限制

| README 句子 | 实现位置或单测名 | 结论 |
| --- | --- | --- |
| 安装包由 `scripts/build-installer.ps1` 生成 `dist/Glasswing-Setup.exe` | `scripts/build-installer.ps1:11-27,133` | 一致 |
| 输出 `SHA256.txt` | `scripts/build-installer.ps1:143-149` | 一致 |
| 内置 C++ 运行库组件 | `installer/Glasswing.iss:57-59`；`build-installer.ps1:92-104` | 一致 |
| 中文向导、标准/自定义安装 | `installer/Glasswing.iss:39` 中文语言文件；Inno Setup 默认向导流程 | 一致 |
| 安装到 `%LOCALAPPDATA%\Programs\Glasswing` | `installer/Glasswing.iss:14,97` | 一致 |
| 无需管理员权限 | `installer/Glasswing.iss:17` `PrivilegesRequired=lowest` | 一致 |
| 不创建桌面或开始菜单快捷方式 | `installer/Glasswing.iss` 无 `[Icons]` 段 | 一致（静态审计） |
| 可选开机自启 | `installer/Glasswing.iss:51-52,62` | 一致 |
| 安装完成后默认启动 | `installer/Glasswing.iss:64-65` `[Run] postinstall` | 一致 |
| 安装前请运行实例退出 | `installer/Glasswing.iss:122-165`；`src/app/support/lifecycle_support.cpp:98-145` | 一致 |
| 卸载移除程序文件与自启项，数据默认保留、可选删除 | `installer/Glasswing.iss:194-244` | 一致 |
| 数据路径 `preferences.txt`/`pinned.txt`/`staging.txt` | `src/app/library_service.cpp:341-349` | 一致 |
| `clipboard\` | `ClipboardHistory::Start` 以 `root\clipboard` 为根（`clipboard_history.cpp:327`） | 一致 |
| `screenshots\` | `ScreenshotStore::Start` 以 `root\screenshots` 为根（`screenshot_store.cpp:268`） | 一致 |
| `logs\glasswing.log` 单文件 8MB、最多 5 份 | `src/base/log_internal.h:14-15`；`src/tests/tests.cpp` `TestLogRotationAndCrashDump` | 一致 |
| `logs\crash-<pid>.dmp` 与 `crash-<pid>.log` 最近 200 条 | `src/base/log.cpp` `CrashFilter`；`src/base/log_internal.cpp` `WriteCrashDump`；`TestLogRotationAndCrashDump` | 一致 |
| 应用不发起任何网络请求 | 全仓静态检索 `WinHTTP`/`WinINet`/`InternetOpen` 为 0；仅测试夹具出现 `https://` 字面量 | 一致（静态审计） |
| 仅在主显示器展示 | `GetPrimaryMonitorRect`（`win_util.cpp:133`） | 一致 |
| 拖入固定限 `.exe`/`.lnk`/`.url` | `dock_window.cpp:68` | 一致 |
| 暂不提供图形化设置界面，偏好以文本文件保存 | 无设置窗口类；`library_service.cpp:341` `preferences.txt` | 一致（静态审计） |
| 系统托盘区与溢出区仍由 Windows 提供 | 只注册托盘图标，不接管托盘窗口（`tray_controller.cpp`） | 一致 |

## 删除的原始句子

| 原句 | 删除原因 |
| --- | --- |
| “播放中延长到 12 秒” | 实现为播放期间完全不自动收起并复位闲置期（`island_layout.cpp:393-396`），不存在 12 秒阈值 |
| “品牌徽记随悬停、按压与点击呈现振翅形态” | 属视觉描述，无法以行为断言或位置逐条对应，避免把观感当契约 |
| “任务栏为不铺底色的透明玻璃……灵动岛……展开时整体置顶于其他窗口” | 合成器呈现细节与 Z 序策略无法在禁用 GUI 验证的约束下证明，按要求删除 |
| “运行中与前台的运行指示平滑过渡，前台切换后立即跟随”中的“立即” | 收敛为“平滑过渡”，由 `TestDockIndicator` 覆盖，删除不可测的时延措辞 |
