# Glasswing 实机功能验证结果

> 执行时间：2026-12-24 · 执行环境：Windows 11，单显示器 1920×1080 @100%，Release 构建
> 验证依据：`docs/phase5-live-verification-plan.md`（S/I/C/P/F/M/D/T 共 65 项）
> 证据目录：`%TEMP%\gw-verify\`（PNG 截图、日志片段、备份）；应用日志：`%LOCALAPPDATA%\Glasswing\logs\glasswing.log`

## 1. 结论摘要

| 维度 | 结果 |
| --- | --- |
| 检查项 | 65 项（S4+I9+C8+P4+F4+M6+D15+T15）：PASS 55（含 3 项修复后 PASS）· BLOCKED 10（环境不具备，均有替代证据或历史日志） |
| 实机发现并修复 | 4 个缺陷（见 §2；含本次会话开始前已修复的启动崩溃），全部经实机复测与回归 |
| 回归 | clean 构建 0 警告；`checks=2965 failures=0`；ctest 10/10；静态门禁 262 文件；公开面 OK；metrics OK |
| 环境恢复 | 主题恢复 `reflection`；`pinned.txt` 恢复 9 项原始顺序；剪贴板 49 条与截图库 47 条由备份恢复；暂存清空；测试临时文件已清理 |

## 2. 实机发现并修复的缺陷

### B1 自绘文字全局缺失（严重）

- 现象：灵动岛列表、任务栏提示、剪贴板/截图行文字全部不显示，仅描边图标与图片可见。
- 根因：`ResourceCache<Key, Value>::Find/Insert` 通过 `&value` 返回条目地址。当 `Value` 为 `Microsoft::WRL::ComPtr` 时，`&` 调用 `ComPtr::operator&`，其代理对象转换为指针时先执行 `*ptr = nullptr`，缓存命中即把文本布局清空，`CreateTextLayout` 的结果永远拿不到。
- 修复：[resource_cache.h](file:///c:/Users/Administrator/Desktop/Glasswing/src/ui/core/render/resource_cache.h) 的 `Find`/`Peek`/`Insert` 改用 `std::addressof`。
- 回归：新增 3 条“重载取址的值类型”断言（`governance_tests.cpp`）；实机复测剪贴板、截图、文件、媒体页文字全部恢复。
- 影响面：仅 `layouts_`（文本布局）使用 `ComPtr` 值类型，因此表现为“只有文字消失”。

### B2 复制的图片无法进入剪贴板历史

- 现象：PowerShell/GDI+ 复制 160×100 图片后，历史无新条目；索引文件不变。
- 根因：GDI+ 写入 `CF_DIB` 时使用 32 位 `BI_BITFIELDS`（掩码 R=0x00FF0000/G=0x0000FF00/B=0x000000FF）。原实现只接受 `BI_RGB`，门禁 `HasReadableDib` 判为不可读，槽位为 `None`；保存端同样拒绝，且没有回退日志。
- 修复：[image_decode.cpp](file:///c:/Users/Administrator/Desktop/Glasswing/src/platform/imaging/image_decode.cpp) 新增 `DibPixelLayout`：接受标准 BGRA 掩码的 `BI_BITFIELDS`（40 字节头 3 掩码、V4/V5 头内部掩码），非标准掩码继续交给 PNG 通道；[clipboard_image.cpp](file:///c:/Users/Administrator/Desktop/Glasswing/src/platform/clipboard/clipboard_image.cpp) 门禁与保存共用该判定。
- 回归：新增 3 条 DIB 布局断言；实机复测条目 `420 image 图片 160 × 100` 入库并显示缩略图，PNG 落盘 659 字节。

### B3 任务栏悬停预览的关闭按钮无效

- 现象：预览卡片右上角关闭按钮有悬停高亮，点击后窗口不关闭、面板不消失。
- 根因：`PreviewWindow` 的关闭/激活回调只把宿主命令 `Post` 到任务栏会话队列，而队列仅在任务栏自身输入消息处理中 `Drain`。点击发生在预览窗口，任务栏收不到消息，命令长期滞留。
- 修复：[dock_window.cpp](file:///c:/Users/Administrator/Desktop/Glasswing/src/ui/taskbar/dock/dock_window.cpp) 在 `OnFrame` 起始处结算队列；[dock_preview_coordinator.cpp](file:///c:/Users/Administrator/Desktop/Glasswing/src/ui/taskbar/dock/dock_preview_coordinator.cpp) 在预览关闭/激活回调后 `RequestFrames()` 驱动一次结算，避免同步重入。
- 回归：实机单窗口场景点击关闭按钮，Notepad 进程从 1 变 0，预览收起。

### B4 启动即崩溃（本次会话开始前已修复，纳入验证基线）

- 根因：`BackdropProbe` 默认构造未初始化 `state_`，首次 `ApplyAppearance` 空互斥体崩溃（0xC0000005）。
- 修复与验证：构造函数初始化 `state_`，新增生命周期测试；本会话多次冷启动、主题切换、全屏切换均未复现。

## 3. 逐项结果

### 3.1 启动与窗口基线

| ID | 结果 | 证据 |
| --- | --- | --- |
| S01 冷启动 | PASS | 多次启动进程存活；日志“Glasswing 启动/图形设备初始化完成”；无新崩溃转储 |
| S02 窗口基线 | PASS | 枚举到 `GlasswingHost/Dock/Island`；Dock 底部居中（694,964-1226,1020），Island 顶部居中（878,10 164×44） |
| S03 闲置收起 | PASS | 静置后 Island 矩形 878,-36，仅顶部条带可见 |
| S04 顶部边缘恢复 | PASS | 鼠标移到 y=4 后恢复速览 790,10-1130,76（340×66） |

### 3.2 灵动岛形态与交互

| ID | 结果 | 证据 |
| --- | --- | --- |
| I01 悬停速览 | PASS | 340×66 速览形态 |
| I02 移出恢复 | PASS | 恢复 164×44 胶囊 |
| I03 点击展开 | PASS | 408×312，四页签可见 |
| I04 页签切换 | PASS | 媒体/剪贴板/截图/文件四页内容与高亮正确（修复 B1 后） |
| I05 点击外部收起 | PASS | 恢复 164×44 |
| I06 展开期不自动收起 | PASS | 移出后静置 7s 仍为 408×312 |
| I07 滚动 | PASS | 滚轮 -360 后列表位移，700ms 内继续缓动到位（平滑/惯性滚动；未单独验证触摸拖拽甩动） |
| I08 滚动位置保留 | PASS | 滚动后切媒体再切回，首行与位移一致 |
| I09 点击内容区不收起 | PASS | 点击空白后仍 408×312 |

### 3.3 剪贴板

| ID | 结果 | 证据 |
| --- | --- | --- |
| C01 文本捕获 | PASS | `GW-VERIFY-C01 033419 文本捕获测试` 条目 418 入库并显示在首行 |
| C02 点击回填 | PASS | `Get-Clipboard` 返回该文本；行尾出现“已复制” |
| C03 图片捕获 | 修复后 PASS | 修复 B2 后条目 420 入库、缩略图与“图片 160 × 100”显示 |
| C04 文件捕获 | PASS | `clip-file.txt` 条目 419，显示文件名 |
| C05 行右键菜单 | PASS | 复制/移除/清理全部；执行“移除”后索引与 `img_420.png` 同步消失 |
| C06 清空 | PASS | 索引仅剩头部；空态“复制的内容会出现在这里 / 支持文本、图片与文件” |
| C07 50 条上限 | PASS | 连续写入 55 条唯一文本后保留 50 条（id 429..478），最旧 5 条被淘汰 |
| C08 超大文本 | BLOCKED | 实机不构造 >256MB 文本；由单元测试覆盖（见 `signal_tests` 负载上限） |

### 3.4 截图

| ID | 结果 | 证据 |
| --- | --- | --- |
| P01 目录入库 | PASS | 写入 `Pictures\Screenshots\Screenshot_gwverify_*.png` 后索引新增 `shot 48 320×180 folder` |
| P02 点击回填 | PASS | 点击行文本区后剪贴板出现 `CF_DIB` 与 `CF_DIBV5`，行尾“已复制” |
| P03 打开/定位 | PASS | “在文件夹中显示”打开 `CabinetWClass` 标题 `screenshots` |
| P04 移除/清空 | PASS | 删除测试条目后索引与 `shot_9a...png` 同步消失；清空后索引仅剩头部、`shot_*.png` 为 0，空态正确 |

### 3.5 文件暂存

| ID | 结果 | 证据 |
| --- | --- | --- |
| F01 拖入暂存 | PASS | 从资源管理器拖入 `alpha.txt`，`staging.txt` 写入 `item ...alpha.txt`，宫格显示图标与“已暂存 1 个项目” |
| F02 定位 | PASS | 右键“在文件夹中显示”打开资源管理器 |
| F03 移除/清空 | PASS | 右键“移除”与空态菜单“清理全部暂存”均使 `staging.txt` 只剩头部 |
| F04 外部删除刷新 | PASS | 暂存后删除源文件，格子图标变为缺失态（透明度降低） |

### 3.6 媒体

| ID | 结果 | 证据 |
| --- | --- | --- |
| M01 会话出现 | PASS | 通过 Media Player 建立 SMTC 会话后，胶囊显示“未知曲目”与播放键；展开页显示来源“媒体播放器”、进度与上一首/播放/下一首 |
| M02 播放/暂停 | PASS | 点击播放后状态由“已暂停”变“正在播放”，按钮变暂停图标 |
| M03 上一首/下一首 | BLOCKED | 合成会话仅单曲，无可切换目标 |
| M04 进度拖拽 | BLOCKED | 合成 WAV 的 SMTC 时间线为 0:00/-0:00，无有效时长可拖拽 |
| M05 播放期常驻 | BLOCKED | 播放器在自动化点击后自行暂停，无法维持真实播放态；展开态常驻已由 I06 覆盖 |
| M06 长标题滚动 | BLOCKED | 合成会话无标题元数据（显示“未知曲目”）；轮播几何由单元测试覆盖 |

### 3.7 悬浮任务栏

| ID | 结果 | 证据 |
| --- | --- | --- |
| D01 固定/运行合并 | PASS | 打开两个 Notepad 后合并为一个运行项追加在固定项之后；图标一次启动后曾短暂显示占位块，随后全部解析（见 §5 观察项） |
| D02 悬停放大与提示 | PASS | 悬停 Edge 图标放大，Tooltip 112×34 显示“Microsoft Ed…”（截断，见 §5） |
| D03 启动/切换/最小化 | PASS | 点击运行图标恢复最小化窗口；再次点击最小化并回到前一前台应用 |
| D04 运行指示 | PASS | Steam/Explorer/Notepad 图标下方有指示点/条，未运行固定项没有 |
| D05 右键菜单 | PASS | 切换到窗口×2/固定到任务栏/新建窗口/在资源管理器中显示/关闭窗口 |
| D06 固定/取消固定 | PASS | 固定后 `pinned.txt` 追加 Notepad（10 项），取消后恢复 9 项 |
| D07 多窗口切换 | PASS | 点击第二个“切换到”后前台句柄切换到另一 Notepad 窗口 |
| D08 关闭窗口 | PASS（备注） | “关闭窗口”关闭该应用全部窗口（本次两个 Notepad 进程均退出），非仅当前窗口 |
| D09 悬停预览 | PASS | 预览面板 410×157，两张 192×109 缩略图卡片与标题 |
| D10 预览切换/关闭 | 修复后 PASS | 点击卡片切换窗口；修复 B3 后关闭按钮可关闭目标窗口 |
| D11 拖拽排序 | PASS | 拖动 QQ 到 Edge 前，`pinned.txt` 顺序变化；再拖回后恢复 Edge/Weixin/QQ |
| D12 拖入固定 | PASS | 拖入 `GWTest.lnk` 后追加为第 6 个固定项，目标 `notepad.exe` 正确解析 |
| D13 非白名单拒绝 | PASS | 拖入 `reject.txt` 后固定项数量不变 |
| D14 固定项过多压缩 | BLOCKED | 未在实机堆叠到溢出阈值；压缩/滚动由 `dock_layout` 单元测试覆盖 |
| D15 主题外观 | PASS | 光感/磨砂/棱镜/自适应切换后任务栏与灵动岛外观随之变化 |

### 3.8 托盘与系统集成

| ID | 结果 | 证据 |
| --- | --- | --- |
| T01 托盘图标矩形 | BLOCKED | 图标位于通知区溢出层，`Shell_NotifyIconGetRect` 返回 False；托盘回调与菜单正常 |
| T02 托盘菜单 | PASS | 显示灵动岛✓/显示任务栏✓/切换主题›/开机自启✓/退出 Glasswing |
| T03 显示/隐藏灵动岛 | PASS | 隐藏后 Island `Visible=False` 且 `island_visible=0`；恢复后 `1` |
| T04 显示/隐藏任务栏 | PASS | Dock 隐藏/显示与 `dock_visible` 同步 |
| T05 五套主题 | PASS | 磨砂/棱镜/自适应切换后 `appearance` 逐一更新并实际换肤；随后通过偏好恢复 `reflection` |
| T06 系统深浅色跟随 | BLOCKED | 需修改系统级 `AppsUseLightTheme` 并广播；为避免影响用户环境未执行 |
| T07 开机自启 | PASS | 关闭后 Run 值删除；开启后恢复原命令行 |
| T08 单实例唤起 | PASS | 第二进程退出码 0；常驻实例显示并展开灵动岛 |
| T09 托盘退出 | PASS | 进程退出；日志“Glasswing 退出”+“log end” |
| T10 `--quit` | PASS | 常驻实例退出，命令返回 1（已退出） |
| T11 数据持久化 | PASS | 重启后剪贴板 49 条、截图 47 条、固定项与主题均恢复 |
| T12 日志与崩溃 | PASS | 无新崩溃；`CrashDumps` 最新转储为修复前 03:00；日志含轮转与结束标记 |
| T13 沉浸抑制 | BLOCKED | 自动化创建的 WinForms 全屏窗口无法取得前台焦点，未触发抑制；历史日志（12-23）有 `foreground_fullscreen=1` 的进入/退出记录 |
| T14 任务栏避让 | PASS | 工作区 0,0-1920,1080（任务栏自动隐藏）；Dock 694,964-1226,1020 完全位于工作区内，底部预留 60px |
| T15 DPI/多显示器 | BLOCKED | 单屏 100% 缩放；DPI 路径由单元测试与既有审计覆盖 |

## 4. 回归与质量门禁

| 命令 | 结果 |
| --- | --- |
| `cmake --build build --config Release --clean-first` | 退出码 0，`warning C`/`warning LNK` 计数 0 |
| `build\Release\GlasswingTests.exe` | `checks=2965 failures=0` |
| `ctest --test-dir build -C Release --output-on-failure` | 10/10 通过 |
| `cmake -DGW_GATE_ROOT=<repo>/src -DGW_GATE_MIN_FILES=220 -P cmake/gate_check.cmake` | OK（262 文件） |
| `scripts/public-surface.ps1 -Mode check -Phase 4` | OK（新增 `DibPixelLayout` 已登记白名单） |
| `scripts/check-metrics.ps1` | OK（128 文件） |

## 5. 观察项与已知风险（不阻断本次验证）

1. 光感/磨砂主题的灵动岛为 0.30/0.68 透明度材质，在浅色应用窗口上方白色文字对比度偏低；属于现有主题设计，建议后续评估可读性下限。
2. 任务栏 Tooltip 宽度固定，`Microsoft Edge` 已显示为 `Microsoft Ed…`，短名称也可能被截断。
3. 应用启动后数秒内，固定项图标可能短暂显示为空占位块，随后解析完成；建议后续检查图标加载优先级或占位态可辨识性。
4. “关闭窗口”菜单关闭该应用全部窗口而非当前窗口，与系统任务栏行为不同，建议明确产品预期。
5. 日志出现 `环境光提交异常频繁 commits=7 noops=3 timeouts=8` 警告，发生在全屏/主题切换实验期间，未影响功能；建议后续核查节流参数。

## 6. 环境恢复

- 主题：已恢复 `appearance=reflection`（用户原始偏好）。
- 固定项：`pinned.txt` 已恢复原始 9 项及顺序（已校验无 BOM 头）。
- 剪贴板：验证中写入 55 条测试文本并清空一次；已用备份恢复 49 条与全部载荷文件。
- 截图库：验证中新增 1 条、清空一次；已用备份恢复 47 条与全部 `shot_*.png`。
- 暂存：测试文件条目已移除；`staging.txt` 仅剩头部。
- 测试临时文件：`%TEMP%\gw-verify\stage\*`、测试 WAV、`Screenshot_gwverify_*.png` 已删除；备份目录保留在 `%TEMP%\gw-verify\*-backup` 供复核。
- 未执行：注销/关机、删除用户数据、修改系统深浅色与 DPI。
