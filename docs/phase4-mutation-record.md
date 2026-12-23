# 阶段 4 定点变异记录（T4.1）

> 基线：`checks=2863 failures=0`（阶段 3）→ T4.1 完成后 `checks=2892 failures=0`
> 方法：按清单逐条修改实现 → `cmake --build build --config Release` → `build\Release\GlasswingTests.exe` 读取失败行 → 立即恢复原实现并复测。
> 不使用随机抽样；每条变异均只改一处，恢复后全量用例回到 0 失败。

## 变异记录

| 断言名 | 文件:行 | 变异 diff | 失败输出 | 结论 |
| --- | --- | --- | --- | --- |
| 超过 256MB 的文本被拒绝 | src/platform/clipboard/clipboard_image.cpp:51<br>用例：src/tests/tests.cpp:746 | `if (byte_count > kMaxPayloadBytes)` → `if (byte_count > kMaxPayloadBytes * 2)` | `FAIL: 超过 256MB 的文本被拒绝`（checks=2892 failures=1） | 断言有效：阈值上界由独立常量约束，放大上限即被捕获 |
| 同版本快照被拒绝 | src/platform/storage/index_writer.cpp:63<br>用例：src/tests/tests.cpp:460 | `source_version <= state_->pending_version` → `source_version < state_->pending_version` | `FAIL: 同版本快照被拒绝`、`FAIL: 写入内容为最新快照`（failures=2） | 断言有效：同版本覆盖被明确拒绝，且落盘内容保持旧快照 |
| 被占用文件区分读取失败 | src/platform/storage/store_format.cpp:139-141<br>用例：src/tests/tests.cpp:168 | 将 `ERROR_SHARING_VIOLATION` 归入 `ReadStatus::Missing` | `FAIL: 被占用文件区分读取失败`、`FAIL: 被占用存储读取失败`、`FAIL: 被占用存储判定为不可写`、`FAIL: 索引不可读时截图库不启用`、`FAIL: 索引被占用时剪贴板历史不启用`（failures=5） | 断言有效：读取失败与首次运行在数据安全路径上不可混同 |
| 截图工具进程识别不区分大小写 | src/platform/capture/screenshot_index.cpp:162<br>用例：src/tests/tests.cpp:330 | `const std::wstring name = Lower(exe_name);` → `const std::wstring name(exe_name);` | `FAIL: 截图工具进程识别：Snipping Tool`、`FAIL: 截图工具进程识别不区分大小写`（failures=2） | 断言有效：进程名归一化是识别的必要条件 |
| 同哈希恰好 8s 仍抑制 | src/platform/capture/screenshot_index.cpp:260<br>用例：src/tests/signal_tests.cpp:607 | `if (delta <= window_ms)` → `if (delta < window_ms)` | `FAIL: 同哈希恰好 8s 仍抑制`、`FAIL: 同哈希 8001ms 恢复接受`（failures=2） | 断言有效：合并窗口边界（含端点）被精确约束 |
| MarkShown 后完成不再发射 SlideCompleted | src/ui/core/window/presence_controller.cpp:414<br>用例：src/tests/presence_tests.cpp:114 | `const bool entering = axes_.state == PresenceState::Entering;` → `const bool entering = axes_.state != PresenceState::Leaving;` | `FAIL: MarkShown 后完成不再发射 SlideCompleted`（failures=1） | 断言有效：滑动完成事件只在真实入场路径发射一次 |
| 结算期间新入队的动作留到下一轮 | src/ui/taskbar/dock/dock_state.cpp:6-14<br>用例：src/tests/dock_state_tests.cpp:49 | 快照结算（`batch.swap`）→ `while (!commands_.empty())` 逐个弹出执行 | `FAIL: 结算期间新入队的动作留到下一轮`（failures=1） | 断言有效：宿主回调不得在当前调用栈内被同步重入 |
| 隐藏窗口不保留周期唤醒 | src/ui/core/window/frame_driver.cpp:8-10<br>用例：src/tests/governance_tests.cpp:214 | 删除 `if (!scene.visible) return false;`，改为 `(void)scene.visible;` | `FAIL: 隐藏窗口不保留周期唤醒` 等 128 条（failures=128，含穷举组合） | 断言有效：帧继续谓词对窗口可见性的短路不可省略 |

## 恢复核验

- 8 条变异全部恢复；`git diff` 中上述实现文件除阶段 1-3 既有改动外无新增差异。
- 恢复后复测：`checks=2892 failures=0`，无残留失败。

## T4.1 新增用例映射（A2 映射表）

| 新增用例 | 对应分支 | 断言名 |
| --- | --- | --- |
| `TestClipboardHistoryLifecycle` | `ClipboardHistory::Start` 索引加载分支（文本/文件两类条目、相对负载名归一化） | 剪贴板历史按索引启动 / 剪贴板索引条目全部加载 / 文本条目预览与相对负载名保持 / 文件条目路径列表保持 |
| `TestClipboardHistoryLifecycle` | `ClipboardHistory::Remove` 命中与未命中分支 | 按 id 移除剪贴板条目 / 移除只影响目标条目 / 移除不存在的条目返回失败 |
| `TestClipboardHistoryLifecycle` | `ClipboardHistory::Clear` 非空分支 | 清空后剪贴板条目集合为空 / 清空递增剪贴板修订号 |
| `TestClipboardHistoryProtectsUnreadableIndex` | `ClipboardHistory::Start` 索引不可读早退分支（数据保护） | 索引被占用时剪贴板历史不启用 / 索引被占用时不删除剪贴板负载 |
| `TestScreenshotStoreIndexLifecycle` | `ScreenshotStore::Start` 索引就绪分支 | 截图库按索引启动 / 截图索引条目全部加载 / 加载不改变截图结构版本 |
| `TestScreenshotStoreIndexLifecycle` | `ScreenshotStore::Remove` 命中/未命中与结构版本递增 | 移除不存在的截图返回失败 / 按 id 移除截图条目 / 移除后截图结构版本前进 |
| `TestScreenshotStoreIndexLifecycle` | `ScreenshotStore::Clear` 代际递增 | 清空递增截图代际 |
| `TestStartupSmoke` | `RemainingMs` 过期/未来分支 | 过期截止时刻剩余为零 / 未来截止时刻返回剩余毫秒 |
| `TestStartupSmoke` | `CurrentModulePath` / `ProcessImagePath` 有效与零进程号分支 | 当前模块路径可解析 / 进程映像路径与模块路径一致 / 零进程号不查询映像路径 |
| `TestStartupSmoke` | `QuitMatchingInstances` 无匹配实例分支（L3 冒烟） | --quit 无同路径实例时返回 0 |
| `TestStoredStreamMediumOwnership` | `STGMEDIUM` 所有权释放路径（替换原恒真断言） | 探针取得存储流的额外引用 / 数据对象销毁后仅探针持有存储流引用 |

## 恒真断言清理

| 位置 | 原断言 | 处理 |
| --- | --- | --- |
| src/tests/tests.cpp:2446（清理前 2317） | `Check(true, "数据对象销毁时平衡释放 IStream 存储介质")` | 删除。改为自行持有 `IStream` 探针引用，在 `data.Reset()` 前后断言引用计数 3 → 2，证明数据对象恰好释放一份 stored 引用 |
