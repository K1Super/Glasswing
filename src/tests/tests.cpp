#include "platform/shell/icon_cache.h"
#include "platform/shell/shell_icon.h"
#include "platform/shell/app_identity.h"
#include "platform/desktop/catalog_events.h"
#include "base/bounded_map.h"
#include "base/image.h"
#include "base/lifetime_token.h"
#include "base/log.h"
#include "base/log_internal.h"
#include "platform/clipboard/clipboard_history.h"
#include "platform/clipboard/clipboard_index.h"
#include "platform/clipboard/clipboard_internal.h"
#include "app/support/lifecycle_support.h"
#include "app/icon_service.h"
#include "app/theme_menu.h"
#include "platform/dragdrop/drag_source.h"
#include "platform/dragdrop/drop_files.h"
#include "platform/dragdrop/drop_paths.h"
#include "platform/imaging/image_decode.h"
#include "platform/immersive/immersive_schedule.h"
#include "platform/media/async_wait.h"
#include "platform/media/media_snapshot_policy.h"
#include "platform/media/media_subscription_policy.h"
#include "platform/media/media_source.h"
#include "platform/media/media_timeline.h"
#include "platform/storage/persistence.h"
#include "platform/storage/pinned_store.h"
#include "platform/storage/preferences.h"
#include "platform/storage/index_writer.h"
#include "platform/runtime/worker_thread.h"
#include "platform/capture/screenshot_index.h"
#include "platform/capture/screenshot_store.h"
#include "platform/storage/staging_store.h"
#include "platform/storage/store_format.h"
#include "platform/storage/store_state.h"
#include "platform/desktop/window_catalog.h"
#include "ui/core/geometry/geometry.h"
#include "ui/core/composition/composition_strip_math.h"
#include "ui/core/theme/contrast.h"
#include "ui/core/render/drag_image.h"
#include "ui/core/motion/entrance_timeline.h"
#include "ui/core/motion/logo_motion.h"
#include "ui/core/motion/motion.h"
#include "ui/core/theme/theme.h"
#include "ui/core/theme/theme_transition.h"
#include "ui/island/island_click_away.h"
#include "ui/island/island_clipboard_text.h"
#include "ui/island/island_draw_util.h"
#include "ui/island/island_layout.h"
#include "ui/overlay/menu_window.h"
#include "ui/overlay/overlay_placement.h"
#include "ui/taskbar/dock/dock_indicator.h"
#include "ui/taskbar/dock/dock_layout.h"
#include "ui/taskbar/model/dock_model.h"
#include "ui/taskbar/preview/preview_layout.h"

#include <windows.h>
#include <objbase.h>
#include <objidl.h>
#include <shlobj.h>
#include <winrt/Windows.Foundation.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <type_traits>
#include <vector>

struct SignalTestSummary {
    int checks{0};
    int failures{0};
};
SignalTestSummary RunSignalTests();

struct ImmersiveTestSummary {
    int checks{0};
    int failures{0};
};
ImmersiveTestSummary RunImmersiveTests();

struct DisplayTestSummary {
    int checks{0};
    int failures{0};
};
DisplayTestSummary RunDisplayTests();

struct RuntimeTestSummary {
    int checks{0};
    int failures{0};
};
RuntimeTestSummary RunRuntimeTests();

struct GovernanceTestSummary {
    int checks{0};
    int failures{0};
};
GovernanceTestSummary RunGovernanceTests();

struct PresenceTestSummary {
    int checks{0};
    int failures{0};
};
PresenceTestSummary RunPresenceTests();

struct IslandStateTestSummary {
    int checks{0};
    int failures{0};
};
IslandStateTestSummary RunIslandStateTests();

struct DockStateTestSummary {
    int checks{0};
    int failures{0};
};
DockStateTestSummary RunDockStateTests();

struct SpectrumTestSummary {
    int checks{0};
    int failures{0};
};
SpectrumTestSummary RunSpectrumTests();
// P0 策略层：Esc、会话冻结、键盘路由、焦点步进与运行标记
void RunP0PolicyTests(int* checks, int* failures);
void RunI18nTests(const std::filesystem::path& root, int* checks, int* failures);
// P3 验收矩阵：主题 × DPI × 高对比、布局命中、绘制预算与边界缺口
void RunP3AcceptanceTests(const std::filesystem::path& root, int* checks, int* failures);
namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::cout << "FAIL: " << message << "\n";
    }
}

void CheckNear(float actual, float expected, float tolerance, const char* message) {
    Check(std::abs(actual - expected) <= tolerance, message);
}

std::filesystem::path TempRoot() {
    // 夹具目录使用 GUID：并发运行或上次异常退出都不会复用同一目录，
    // 也保证测试只落在系统临时目录，不触碰真实用户数据目录。
    GUID guid{};
    wchar_t guid_text[64]{};
    std::wstring suffix;
    if (SUCCEEDED(CoCreateGuid(&guid)) && StringFromGUID2(guid, guid_text, 64) > 0) {
        suffix.assign(guid_text);
    }
    if (suffix.empty()) {
        suffix = std::to_wstring(GetCurrentProcessId());
    }
    const auto root = std::filesystem::temp_directory_path() / (L"GlasswingTests-" + suffix);
    std::error_code error;
    std::filesystem::create_directories(root, error);
    return root;
}

void TestStoreFormat(const std::filesystem::path& root) {
    using gw::store::EscapeField;
    using gw::store::UnescapeField;
    const std::wstring raw = L"a%09b\tc\r\nd%25";
    Check(UnescapeField(EscapeField(raw)) == raw, "转义往返保持一致");
    Check(UnescapeField(L"bad%ZZ") == L"bad%ZZ", "非法转义保持原样");

    const std::wstring path = (root / L"lines.txt").wstring();
    const std::vector<std::wstring> lines = {L"one", L"two\tthree", L"雨"};
    Check(gw::store::WriteLines(path, lines), "行式存储写入成功");
    const auto read = gw::store::ReadLines(path);
    Check(read.status == gw::store::ReadStatus::Ok && read.lines == lines,
          "行式存储读取一致");
    const auto missing = gw::store::ReadLines((root / L"absent.txt").wstring());
    Check(missing.status == gw::store::ReadStatus::Missing, "缺失文件区分为首次运行");
    const std::wstring empty_path = (root / L"empty.txt").wstring();
    {
        HANDLE empty = CreateFileW(empty_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(empty != INVALID_HANDLE_VALUE, "空文件创建成功");
        if (empty != INVALID_HANDLE_VALUE) {
            CloseHandle(empty);
        }
    }
    const auto empty = gw::store::ReadLines(empty_path);
    Check(empty.status == gw::store::ReadStatus::Empty, "空文件判定为空索引");
    const std::wstring locked_path = (root / L"locked.txt").wstring();
    Check(gw::store::WriteLines(locked_path, {L"line"}), "锁定用例准备成功");
    HANDLE exclusive = CreateFileW(locked_path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(exclusive != INVALID_HANDLE_VALUE, "独占句柄打开成功");
    const auto locked = gw::store::ReadLines(locked_path);
    Check(locked.status == gw::store::ReadStatus::Unreadable, "被占用文件区分读取失败");
    if (exclusive != INVALID_HANDLE_VALUE) {
        CloseHandle(exclusive);
    }
}

void TestPinnedStore(const std::filesystem::path& root) {
    gw::PinnedStore store;
    const std::wstring path = (root / L"pinned.txt").wstring();
    store.Load(path);
    gw::PinnedItem first{L"aumid:calc", L"计算器", L"", L"Microsoft.WindowsCalculator"};
    gw::PinnedItem second{L"path:c:\\tools\\editor.exe", L"编辑器", L"C:\\Tools\\Editor.exe",
                          L""};
    gw::PinnedItem third{L"url:https://example.com", L"示例\t站点", L"C:\\示例%20.url", L""};
    Check(store.Add(first), "新增第一项");
    Check(store.Add(second), "新增第二项");
    Check(store.Add(third), "新增第三项");
    Check(!store.Add(first), "重复项不新增");
    Check(store.items().size() == 3, "重复项移动到末尾后数量不变");
    Check(store.items().back().key == first.key, "重复项移动到末尾");
    Check(store.Move(2, 0), "移动固定项");
    Check(store.items().front().key == first.key, "移动后顺序正确");
    Check(store.Save(), "固定项保存成功");

    gw::PinnedStore loaded;
    Check(loaded.Load(path) == gw::store::ReadStatus::Ok, "固定项加载成功");
    Check(loaded.items() == store.items(), "固定项往返一致");
    Check(loaded.Remove(second.key), "移除固定项");
    Check(loaded.Insert(second, 0), "按位置插入固定项");
    Check(loaded.items().front().key == second.key, "插入位置正确");
}

void TestPinnedIdentityDedupe() {
    gw::PinnedStore store;
    gw::PinnedItem path_form{L"path:d:\\software\\chat\\chat.exe", L"聊天",
                             L"C:\\Users\\Public\\Desktop\\聊天.lnk", L"",
                             L"D:\\Software\\Chat\\Chat.exe"};
    gw::PinnedItem aumid_form{L"aumid:chat.app", L"聊天", L"C:\\Users\\Public\\Desktop\\聊天.lnk",
                              L"Chat.App", L"D:\\Software\\Chat\\Chat.exe"};
    Check(store.Add(path_form), "身份去重：新增路径形式固定项");
    Check(!store.Add(aumid_form), "身份去重：同一应用的另一种身份不重复新增");
    Check(store.items().size() == 1, "身份去重后只保留一项");
    Check(store.items().front().key == aumid_form.key, "身份去重保留最新身份信息");
    Check(!store.Insert(path_form, 0), "身份去重：按位置插入也不新增");
    Check(store.items().size() == 1, "按位置插入后仍只有一项");
}

void TestAppIdentity() {
    Check(gw::SameAppIdentity(L"Chat.App", L"D:\\Software\\Chat\\Chat.exe", L"CHAT.APP",
                              L"D:\\Other\\Chat.exe"),
          "AUMID 相同即为同一应用");
    Check(gw::SameAppIdentity(L"Valve.Steam.Client", L"D:\\Steam\\steam.exe", L"Steam",
                              L"D:\\Steam\\steam.exe"),
          "同一可执行文件不因 AUMID 不同而拆成两条");
    Check(!gw::SameAppIdentity(L"App.One",
                               L"C:\\Windows\\System32\\ApplicationFrameHost.exe", L"App.Two",
                               L"C:\\Windows\\System32\\ApplicationFrameHost.exe"),
          "宿主进程承载的打包应用按 AUMID 区分");
    Check(gw::IsSharedHostExecutable(L"C:\\Windows\\System32\\WWAHost.exe"),
          "多应用宿主进程识别");
    Check(gw::SameAppIdentity(L"", L"D:\\Software\\Chat\\Chat.exe", L"Chat.App",
                              L"D:\\Software\\Chat\\Chat.exe"),
          "一侧缺 AUMID 时按可执行文件身份合并");
    Check(!gw::SameAppIdentity(L"", L"D:\\Software\\Chat\\Chat.exe", L"", L""),
          "缺少身份证据不合并");
    Check(gw::SameExecutablePath(L"C:\\Program Files\\Glasswing\\Glasswing.exe",
                                 L"c:\\program files\\glasswing\\GLASSWING.EXE"),
          "可执行文件路径比较不区分大小写");
    Check(!gw::SameExecutablePath(L"C:\\Program Files\\Glasswing\\Glasswing.exe",
                                  L"C:\\Other\\Glasswing.exe"),
          "不同目录的副本不是同一文件");
    Check(!gw::SameExecutablePath(L"", L"C:\\Program Files\\Glasswing\\Glasswing.exe"),
          "空路径不匹配任何文件");
    Check(gw::SameExecutablePath(
              L"C:\\Program Files\\.\\Glasswing\\..\\Glasswing\\Glasswing.exe",
              L"C:\\Program Files\\Glasswing\\Glasswing.exe"),
          "路径中的相对片段按规范化结果比较");
}

void TouchFile(const std::filesystem::path& path) {
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
    }
}

void TestSteamIdentityMerge(const std::filesystem::path& root) {
    const auto steam = root / L"steam_case" / L"Steam";
    const auto cef = steam / L"bin" / L"cef" / L"cef.win64";
    std::filesystem::create_directories(cef);
    TouchFile(steam / L"steam.exe");
    TouchFile(cef / L"steamwebhelper.exe");

    std::wstring helper = (cef / L"steamwebhelper.exe").wstring();
    std::wstring helper_aumid = L"Valve.Steam.Client";
    Check(gw::NormalizeWindowIdentity(&helper, &helper_aumid), "Steam 辅助进程归并到客户端");
    Check(_wcsicmp(helper.c_str(), (steam / L"steam.exe").wstring().c_str()) == 0,
          "归并后身份指向 steam.exe");
    Check(helper_aumid.empty(), "归并后清除辅助进程窗口的 AUMID");

    std::wstring editor = L"C:\\Tools\\Editor.exe";
    std::wstring editor_aumid = L"Editor.App";
    Check(!gw::NormalizeWindowIdentity(&editor, &editor_aumid), "普通进程不参与归并");
    Check(editor == L"C:\\Tools\\Editor.exe" && editor_aumid == L"Editor.App",
          "未归并时身份保持不变");

    const auto orphan = root / L"steam_case" / L"Orphan" / L"bin" / L"cef" / L"cef.win64";
    std::filesystem::create_directories(orphan);
    TouchFile(orphan / L"steamwebhelper.exe");
    std::wstring orphan_helper = (orphan / L"steamwebhelper.exe").wstring();
    std::wstring orphan_aumid = L"Valve.Steam.Client";
    Check(!gw::NormalizeWindowIdentity(&orphan_helper, &orphan_aumid),
          "找不到客户端本体时不归并");
    Check(orphan_aumid == L"Valve.Steam.Client", "不归并时保留原 AUMID");
}

void TestStagingStore(const std::filesystem::path& root) {
    gw::StagingStore store;
    const std::wstring path = (root / L"staging.txt").wstring();
    store.Load(path);
    Check(store.Add(L"C:\\Data\\report.pdf") == gw::StagingAddResult::Added, "新增暂存文件");
    Check(store.Add(L"c:\\data\\REPORT.pdf") == gw::StagingAddResult::Duplicate,
          "大小写不同视为同一文件并返回重复");
    Check(store.Add(L"D:\\图片\\雨.png") == gw::StagingAddResult::Added, "新增中文路径");
    Check(store.Save(), "暂存保存成功");
    gw::StagingStore loaded;
    Check(loaded.Load(path) == gw::store::ReadStatus::Ok, "暂存加载成功");
    Check(loaded.items() == store.items(), "暂存往返一致");
    Check(loaded.Remove(L"D:\\图片\\雨.png"), "移除暂存文件");
    Check(loaded.items().size() == 1, "移除后数量正确");
}

void TestScreenshotIndex() {
    gw::ScreenshotMeta meta;
    meta.id = 7;
    meta.captured_ms = 1700000000000ull;
    meta.pixel_hash = 0x1122334455667788ull;
    meta.width = 2560;
    meta.height = 1440;
    meta.source = gw::ScreenshotSource::Folder;
    meta.file_name = L"shot_1122334455667788.png";

    const auto lines = gw::SerializeScreenshotIndex({meta});
    Check(lines.size() == 2 && lines.front() == gw::kScreenshotIndexHeader,
          "截图索引写入头与单条记录");
    gw::ScreenshotMeta parsed;
    Check(gw::ParseScreenshotIndexLine(lines[1], &parsed), "截图索引行可解析");
    Check(parsed.id == meta.id && parsed.pixel_hash == meta.pixel_hash &&
              parsed.width == meta.width && parsed.height == meta.height &&
              parsed.source == gw::ScreenshotSource::Folder &&
              parsed.file_name == meta.file_name,
          "截图索引往返一致");

    Check(!gw::ParseScreenshotIndexLine(L"shot\t0\t1\t2\t3\t4\tclipboard\tx.png", &parsed),
          "零 id 行被拒绝");
    Check(!gw::ParseScreenshotIndexLine(L"shot\t1\t2\t3\t4\t5\tclipboard\t..\\x.png",
                                        &parsed),
          "带目录成分的文件名被拒绝");
    Check(!gw::ParseScreenshotIndexLine(L"entry\t1\t2\t3\t4\t5\tclipboard\tx.png", &parsed),
          "非截图记录被拒绝");

    Check(gw::IsScreenshotProducerName(L"SnippingTool.exe"), "截图工具进程识别：Snipping Tool");
    Check(gw::IsScreenshotProducerName(L"ScreenSketch.EXE"), "截图工具进程识别不区分大小写");
    Check(!gw::IsScreenshotProducerName(L"chrome.exe"), "普通图片复制进程不视为截图");
    Check(gw::IsScreenshotProducerName(L"ms-screenclip.exe"),
          "Windows 11 截图覆盖层进程被识别");
    // 系统截图由剪贴板服务窗口写入：进程名是 svchost，只有窗口类能区分
    Check(gw::IsScreenshotClipboardSource(L"svchost.exe", L"CLIPBRDWNDCLASS", false),
          "剪贴板服务写入的图片视为系统截图");
    Check(gw::IsScreenshotClipboardSource(L"", L"clipbrdwndclass", false),
          "无进程名但来自剪贴板服务仍视为系统截图");
    Check(gw::IsScreenshotClipboardSource(L"explorer.exe", L"", true),
          "explorer 整屏尺寸视为系统截图");
    Check(!gw::IsScreenshotClipboardSource(L"explorer.exe", L"", false),
          "explorer 非整屏不视为系统截图");
    Check(!gw::IsScreenshotClipboardSource(L"chrome.exe", L"Chrome_WidgetWin_1", true),
          "普通应用复制图片不入截图库");
    Check(!gw::IsScreenshotClipboardSource(L"svchost.exe", L"Shell_TrayWnd", false),
          "非剪贴板服务窗口不误收");
    Check(gw::IsScreenshotImageFile(L"Screenshot (1).PNG"), "截图目录候选文件识别");
    Check(!gw::IsScreenshotImageFile(L"notes.txt"), "非位图扩展名被拒绝");

    std::uint64_t hash = 0;
    Check(gw::ParseHashFromFileName(L"shot_1122334455667788.png", &hash) &&
              hash == 0x1122334455667788ull,
          "截图文件名可解析出内容哈希");
    Check(!gw::ParseHashFromFileName(L"shot_11223344556677.png", &hash),
          "长度不足的文件名被拒绝");
    Check(!gw::ParseHashFromFileName(L"shot_1122334455667788.jpg", &hash),
          "非 PNG 文件名被拒绝");
    Check(!gw::ParseHashFromFileName(L"../shot_1122334455667788.png", &hash),
          "带目录成分的文件名被拒绝");
}

void TestClipboardIndex() {
    gw::ClipIndexEntry entry;
    entry.id = 11;
    entry.kind = gw::ClipKind::Files;
    entry.timestamp_ms = 1700000000123ull;
    entry.content_hash = 0xABCDEF0123456789ull;
    entry.payload_path = L"C:\\data\\payload-11.bin";
    // 制表符与换行都必须经由转义往返，不能破坏行式结构
    entry.preview = L"第一行\t第二行\n第三行";
    entry.files = {L"C:\\a.txt", L"D:\\带 空格\\b.txt"};

    const auto lines = gw::SerializeClipboardIndex({entry});
    Check(lines.size() == 2 && lines.front() == gw::kClipboardIndexHeader,
          "剪贴板索引写入头与单条记录");
    gw::ClipIndexEntry parsed;
    Check(gw::ParseClipboardIndexLine(lines[1], &parsed), "剪贴板索引行可解析");
    Check(parsed.id == entry.id && parsed.kind == gw::ClipKind::Files &&
              parsed.timestamp_ms == entry.timestamp_ms &&
              parsed.content_hash == entry.content_hash &&
              parsed.preview == entry.preview && parsed.files == entry.files &&
              parsed.payload_path == entry.payload_path,
          "剪贴板索引往返一致");

    Check(!gw::ParseClipboardIndexLine(L"entry\t0\ttext\t1\t2\t\t\t", &parsed),
          "零 id 的剪贴板行被拒绝");
    Check(!gw::ParseClipboardIndexLine(L"entry\t1\ttext\t1\t2\t\t", &parsed),
          "字段数不足的剪贴板行被拒绝");
    Check(!gw::ParseClipboardIndexLine(L"note\t1\ttext\t1\t2\t\t\t", &parsed),
          "非剪贴板记录被拒绝");
    Check(!gw::ParseClipboardIndexLine(L"entry\tx\ttext\t1\t2\t\t\t", &parsed),
          "非数字 id 的剪贴板行被拒绝");
    Check(gw::ClipKindFromText(L"image") == gw::ClipKind::Image &&
              gw::ClipKindFromText(L"files") == gw::ClipKind::Files &&
              gw::ClipKindFromText(L"unknown") == gw::ClipKind::Text,
          "剪贴板类型标记解析稳定");
}

void TestPersistence(const std::filesystem::path& root) {
    const std::wstring path = (root / L"persist.txt").wstring();
    {
        gw::Persistence persistence;
        persistence.Queue(path, {L"glasswing.test/1", L"first"});
        // 同一路径的后提交覆盖先提交：落盘只保留最后一份快照
        persistence.Queue(path, {L"glasswing.test/1", L"second"});
        persistence.Flush();
    }
    const auto read = gw::store::ReadLines(path);
    Check(read.status == gw::store::ReadStatus::Ok && read.lines.size() == 2 &&
              read.lines[1] == L"second",
          "持久化只落盘最后一份快照");

    {
        gw::Persistence persistence;
        persistence.Queue(path, {L"glasswing.test/1", L"third"});
    }
    const auto destroyed = gw::store::ReadLines(path);
    Check(destroyed.status == gw::store::ReadStatus::Ok && destroyed.lines.size() == 2 &&
              destroyed.lines[1] == L"third",
          "析构收尾会写完剩余快照");
}

// 索引写入 spy：记录调用次数与最后快照，可注入失败与阻塞。
class SpyIndexBackend final : public gw::IIndexBackend {
public:
    bool WriteAtomic(const std::wstring&,
                     const std::vector<std::wstring>& lines) override {
        entered.store(true);
        while (block.load()) {
            Sleep(1);
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            last_lines = lines;
        }
        if (fail_next.exchange(false)) {
            return false;
        }
        ++writes;
        return true;
    }

    std::atomic<int> writes{0};
    std::atomic<bool> fail_next{false};
    std::atomic<bool> block{false};
    std::atomic<bool> entered{false};
    std::mutex mutex;
    std::vector<std::wstring> last_lines;
};

void TestIndexWriter() {
    using QueueResult = gw::IndexWriter::QueueResult;
    using FlushResult = gw::IndexWriter::FlushResult;

    auto backend = std::make_shared<SpyIndexBackend>();
    gw::IndexWriter writer(L"mem-index", backend);
    Check(writer.Flush(10) == FlushResult::Durable, "无待写快照时 Flush 直接完成");
    Check(writer.Queue(5, {L"v5"}) == QueueResult::Accepted, "索引首次快照被接纳");
    Check(writer.Queue(4, {L"v4"}) == QueueResult::RejectedStale, "旧版本快照被拒绝");
    Check(writer.Queue(5, {L"v5b"}) == QueueResult::RejectedStale, "同版本快照被拒绝");
    Check(writer.Flush(500) == FlushResult::Durable, "索引写入完成");
    Check(writer.last_written_version() == 5, "写入版本前进到快照版本");
    Check(backend->writes.load() == 1, "单一快照只写一次");
    Check(backend->last_lines == std::vector<std::wstring>{L"v5"}, "写入内容为最新快照");

    Check(writer.Queue(6, {L"v6"}) == QueueResult::Accepted, "较新快照被接纳");
    Check(writer.Queue(7, {L"v7"}) == QueueResult::Accepted, "连续快照合并排队");
    Check(writer.Flush(500) == FlushResult::Durable, "合并快照写入完成");
    Check(writer.last_written_version() == 7 && backend->writes.load() == 2,
          "排队只落盘最新快照");
    Check(backend->last_lines == std::vector<std::wstring>{L"v7"}, "排队内容为最新版本");

    writer.MarkReadOnly();
    Check(writer.readonly(), "只读标记立即生效");
    Check(writer.Queue(8, {L"v8"}) == QueueResult::RejectedReadOnly, "只读后拒绝新快照");
    Check(writer.Flush(500) == FlushResult::ReadOnly, "只读后写盘请求返回只读");
    Check(backend->writes.load() == 2, "只读后零写盘");

    auto failing = std::make_shared<SpyIndexBackend>();
    gw::IndexWriter retry(L"mem-retry", failing);
    failing->fail_next.store(true);
    Check(retry.Queue(1, {L"v1"}) == QueueResult::Accepted, "失败用例快照已排队");
    Check(retry.Flush(500) == FlushResult::Abandoned, "写盘失败返回放弃");
    Check(retry.last_written_version() == 0 && failing->writes.load() == 0,
          "写盘失败不推进版本");
    Check(retry.Flush(500) == FlushResult::Durable, "重试后写入成功");
    Check(retry.last_written_version() == 1 && failing->writes.load() == 1,
          "重试落盘并推进版本");
    Check(failing->last_lines == std::vector<std::wstring>{L"v1"}, "重试快照内容保持");

    // 租约占用：另一写者在途时，本次 Flush 在预算内有界放弃。
    auto slow = std::make_shared<SpyIndexBackend>();
    slow->block.store(true);
    gw::IndexWriter busy(L"mem-busy", slow);
    Check(busy.Queue(1, {L"v1"}) == QueueResult::Accepted, "租约用例快照已排队");
    gw::WorkerThread writer_thread;
    Check(writer_thread.Start([&busy](std::shared_ptr<gw::WorkerToken>) {
              (void)busy.Flush(500);
          }),
          "后台写者启动");
    for (int i = 0; i < 500 && !slow->entered.load(); ++i) {
        Sleep(1);
    }
    Check(slow->entered.load(), "后台写者进入写盘");
    Check(busy.Flush(10) == FlushResult::Abandoned, "租约被占用时有界放弃");
    slow->block.store(false);
    Check(writer_thread.JoinFor(2000) == gw::WorkerThread::JoinResult::Joined,
          "后台写者完成汇合");
    Check(busy.last_written_version() == 1, "原写者完成写入并推进版本");

    // 在途写入期间请求只读：当前写完成后生效。
    auto blocked = std::make_shared<SpyIndexBackend>();
    blocked->block.store(true);
    gw::IndexWriter writing(L"mem-readonly", blocked);
    Check(writing.Queue(1, {L"v1"}) == QueueResult::Accepted, "只读用例快照已排队");
    gw::WorkerThread writing_thread;
    Check(writing_thread.Start([&writing](std::shared_ptr<gw::WorkerToken>) {
              (void)writing.Flush(500);
          }),
          "只读用例后台写者启动");
    for (int i = 0; i < 500 && !blocked->entered.load(); ++i) {
        Sleep(1);
    }
    Check(blocked->entered.load(), "只读用例写者进入写盘");
    writing.MarkReadOnly();
    Check(!writing.readonly(), "写者在途时只读标记挂起");
    blocked->block.store(false);
    Check(writing_thread.JoinFor(2000) == gw::WorkerThread::JoinResult::Joined,
          "只读用例写者完成汇合");
    Check(writing.readonly(), "当前写完成后只读生效");
    Check(writing.Queue(2, {L"v2"}) == QueueResult::RejectedReadOnly,
          "在途写完成后拒绝新快照");
    Check(blocked->writes.load() == 1, "在途写只发生一次");
}

// 存储可写性闸门：六态分类、备份与写权限探测必须与保存结果一致。
void TestStoreGate(const std::filesystem::path& root) {
    using gw::store::ReadStatus;
    const auto valid = [](const std::vector<std::wstring>& lines) {
        return !lines.empty() && lines.front() == L"glasswing.gate/1";
    };
    const auto backup_exists = [](const std::wstring& path, const wchar_t* kind) {
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW((path + L"." + kind + L"-*").c_str(), &data);
        const bool found = find != INVALID_HANDLE_VALUE;
        if (found) {
            FindClose(find);
        }
        return found;
    };

    const std::wstring missing = (root / L"gate-missing.txt").wstring();
    auto load = gw::store::LoadStore(root.wstring(), missing, valid);
    Check(load.status == ReadStatus::Missing && load.writable && !load.index_ok,
          "缺失存储可写但索引未就绪");

    const std::wstring empty = (root / L"gate-empty.txt").wstring();
    {
        HANDLE file = CreateFileW(empty.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(file != INVALID_HANDLE_VALUE, "空存储用例文件创建成功");
        if (file != INVALID_HANDLE_VALUE) {
            CloseHandle(file);
        }
    }
    load = gw::store::LoadStore(root.wstring(), empty, valid);
    Check(load.status == ReadStatus::Empty && load.writable && !load.index_ok,
          "空存储可写但索引未就绪");
    Check(backup_exists(empty, L"empty"), "空存储在保存前保留副本");

    // 超限文件走同目录移动备份：避免在界面线程同步复制大文件
    const std::wstring oversize = (root / L"gate-oversize.txt").wstring();
    {
        HANDLE file = CreateFileW(oversize.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(file != INVALID_HANDLE_VALUE, "超限用例文件创建成功");
        if (file != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER size{};
            size.QuadPart = 64ll * 1024ll * 1024ll + 1ll;
            const bool extended =
                SetFilePointerEx(file, size, nullptr, FILE_BEGIN) != FALSE &&
                SetEndOfFile(file) != FALSE;
            Check(extended, "超限用例文件扩展成功");
            CloseHandle(file);
        }
    }
    load = gw::store::LoadStore(root.wstring(), oversize, valid);
    Check(load.status == ReadStatus::Oversize && load.writable && !load.index_ok,
          "超限存储可写但索引未就绪");
    Check(GetFileAttributesW(oversize.c_str()) == INVALID_FILE_ATTRIBUTES,
          "超限文件已移入备份");
    Check(backup_exists(oversize, L"oversize"), "超限备份文件存在");

    const std::wstring corrupt = (root / L"gate-corrupt.txt").wstring();
    Check(gw::store::WriteLines(corrupt, {L"garbage"}), "损坏用例文件写入成功");
    load = gw::store::LoadStore(root.wstring(), corrupt, valid);
    Check(load.status == ReadStatus::Corrupt && load.writable && !load.index_ok,
          "损坏存储备份成功后允许重建");
    Check(GetFileAttributesW(corrupt.c_str()) == INVALID_FILE_ATTRIBUTES,
          "损坏文件已移入备份");
    Check(backup_exists(corrupt, L"corrupt"), "损坏备份文件存在");

    const std::wstring locked_corrupt = (root / L"gate-corrupt-locked.txt").wstring();
    Check(gw::store::WriteLines(locked_corrupt, {L"garbage"}), "备份失败用例文件写入成功");
    HANDLE lock = CreateFileW(locked_corrupt.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(lock != INVALID_HANDLE_VALUE, "备份失败用例占用句柄打开成功");
    load = gw::store::LoadStore(root.wstring(), locked_corrupt, valid);
    Check(load.status == ReadStatus::Corrupt && !load.writable,
          "损坏备份失败时进入不可写");
    if (lock != INVALID_HANDLE_VALUE) {
        CloseHandle(lock);
    }

    const std::wstring readonly = (root / L"gate-readonly.txt").wstring();
    gw::PinnedStore writer;
    writer.Add(gw::PinnedItem{L"aumid:gate", L"闸门", L"", L"Gate.App", L""});
    writer.SetPathForTest(readonly);
    Check(writer.Save(), "只读用例准备写入成功");
    Check(SetFileAttributesW(readonly.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE,
          "只读属性设置成功");
    gw::PinnedStore reader;
    Check(reader.Load(readonly) == ReadStatus::Ok, "只读存储仍可读取");
    Check(!reader.writable(), "只读存储被判定为不可写");
    const auto before = gw::store::ReadLines(readonly);
    Check(!reader.Save(), "只读存储拒绝保存");
    const auto after = gw::store::ReadLines(readonly);
    Check(after.lines == before.lines, "保存被拒后原文件字节不变");
    SetFileAttributesW(readonly.c_str(), FILE_ATTRIBUTE_NORMAL);

    const std::wstring occupied = (root / L"gate-occupied.txt").wstring();
    writer.SetPathForTest(occupied);
    Check(writer.Save(), "占用用例准备写入成功");
    HANDLE exclusive = CreateFileW(occupied.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(exclusive != INVALID_HANDLE_VALUE, "占用用例独占句柄打开成功");
    gw::PinnedStore occupied_reader;
    Check(occupied_reader.Load(occupied) == ReadStatus::Unreadable,
          "被占用存储读取失败");
    Check(!occupied_reader.writable(), "被占用存储判定为不可写");
    Check(!occupied_reader.Save(), "被占用存储拒绝保存");
    if (exclusive != INVALID_HANDLE_VALUE) {
        CloseHandle(exclusive);
    }
}

// 持久化失败：置脏、预算内重试、退出 drain 与失败计数。
void TestPersistenceFailure(const std::filesystem::path& root) {
    const std::wstring path = (root / L"persist-fail.txt").wstring();
    Check(gw::store::WriteLines(path, {L"original"}), "失败用例原文件写入成功");
    HANDLE exclusive = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(exclusive != INVALID_HANDLE_VALUE, "失败用例独占句柄打开成功");
    {
        gw::Persistence persistence;
        persistence.Queue(path, {L"new"});
        persistence.Flush();
        Check(persistence.failure_count() > 0, "写失败计数经结果通道可见");
        Check(persistence.dirty(), "写失败后快照保持待写");
    }
    if (exclusive != INVALID_HANDLE_VALUE) {
        CloseHandle(exclusive);
    }
    const auto unchanged = gw::store::ReadLines(path);
    Check(unchanged.status == gw::store::ReadStatus::Ok &&
              unchanged.lines == std::vector<std::wstring>{L"original"},
          "写失败时原文件字节不变");
    {
        gw::Persistence retry;
        retry.Queue(path, {L"new"});
        retry.Flush();
        Check(retry.failure_count() == 0 && !retry.dirty(), "解锁后退出前 drain 完成");
    }
    const auto flushed = gw::store::ReadLines(path);
    Check(flushed.status == gw::store::ReadStatus::Ok &&
              flushed.lines == std::vector<std::wstring>{L"new"},
          "重试快照成功落盘");
}

// 截图库回收闸门：索引不可读或为空时，两阶段回收必须保持 0 且不动负载文件。
void TestScreenshotStoreReclaim(const std::filesystem::path& root) {
    const auto watch = root / L"shot-watch";
    std::filesystem::create_directories(watch);
    {
        const auto case_root = root / L"shot-case-unreadable";
        const auto dir = case_root / L"screenshots";
        std::filesystem::create_directories(dir);
        const std::wstring index = (dir / L"index.txt").wstring();
        Check(gw::store::WriteLines(index, {gw::kScreenshotIndexHeader}),
              "不可读索引用例写入成功");
        HANDLE lock = CreateFileW(index.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(lock != INVALID_HANDLE_VALUE, "不可读索引用例独占句柄打开成功");
        gw::ScreenshotStore store(watch.wstring());
        Check(!store.Start(nullptr, case_root.wstring()), "索引不可读时截图库不启用");
        Check(store.reclaimed_files() == 0, "索引不可读时回收计数为 0");
        if (lock != INVALID_HANDLE_VALUE) {
            CloseHandle(lock);
        }
    }
    {
        const auto case_root = root / L"shot-case-empty";
        const auto dir = case_root / L"screenshots";
        std::filesystem::create_directories(dir);
        const std::wstring index = (dir / L"index.txt").wstring();
        HANDLE index_file = CreateFileW(index.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(index_file != INVALID_HANDLE_VALUE, "空索引用例创建成功");
        if (index_file != INVALID_HANDLE_VALUE) {
            CloseHandle(index_file);
        }
        const auto payload = dir / L"shot_0123456789abcdef.png";
        HANDLE payload_file = CreateFileW(payload.c_str(), GENERIC_WRITE, 0, nullptr,
                                          CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(payload_file != INVALID_HANDLE_VALUE, "孤儿负载创建成功");
        if (payload_file != INVALID_HANDLE_VALUE) {
            const char bytes[] = "not-a-png";
            DWORD written = 0;
            WriteFile(payload_file, bytes, sizeof(bytes) - 1, &written, nullptr);
            CloseHandle(payload_file);
        }
        gw::ScreenshotStore store(watch.wstring());
        Check(store.Start(nullptr, case_root.wstring()), "空索引时截图库启动");
        store.Stop();
        Check(store.reclaimed_files() == 0, "空索引启动后回收计数为 0");
        Check(GetFileAttributesW(payload.c_str()) != INVALID_FILE_ATTRIBUTES,
              "空索引启动后负载文件保持不变");
    }
}

// 剪贴板文本策略：200MB 接纳但缓存封顶 64KB；300MB 拒绝。
void TestClipboardTextPolicy() {
    using gw::clipboard_internal::EvaluateClipTextAdmission;
    const auto tiny = EvaluateClipTextAdmission(100);
    Check(tiny.accept && tiny.cache_chars == 50, "普通文本完整缓存");

    const auto large = EvaluateClipTextAdmission(200ull * 1024ull * 1024ull);
    Check(large.accept, "200MB 文本被接纳");
    Check(large.cache_chars * sizeof(wchar_t) <= 64ull * 1024ull,
          "大文本内存缓存不超过 64KB");
    Check(large.cache_chars == gw::clipboard_internal::kTextCacheChars,
          "大文本缓存截断到上限");

    const auto huge = EvaluateClipTextAdmission(300ull * 1024ull * 1024ull);
    Check(!huge.accept && huge.cache_chars == 0, "超过 256MB 的文本被拒绝");
}

// L2：剪贴板历史按索引恢复条目，并支持单条移除与清空；只使用临时根，不触碰用户剪贴板。
void TestClipboardHistoryLifecycle(const std::filesystem::path& root) {
    const auto case_root = root / L"clip-lifecycle";
    const auto dir = case_root / L"clipboard";
    std::filesystem::create_directories(dir);
    TouchFile(dir / L"txt_00000000000000a1.txt");

    std::vector<gw::ClipIndexEntry> metas;
    gw::ClipIndexEntry text;
    text.id = 1;
    text.kind = gw::ClipKind::Text;
    text.timestamp_ms = 1700000000000ull;
    text.content_hash = 0x1111ull;
    text.payload_path = L"txt_00000000000000a1.txt";
    text.preview = L"第一行预览";
    metas.push_back(text);
    gw::ClipIndexEntry files;
    files.id = 2;
    files.kind = gw::ClipKind::Files;
    files.timestamp_ms = 1700000001000ull;
    files.content_hash = 0x2222ull;
    files.preview = L"两个文件";
    files.files = {L"C:\\a.txt", L"C:\\b.txt"};
    metas.push_back(files);
    Check(gw::store::WriteLines((dir / L"index.txt").wstring(),
                                gw::SerializeClipboardIndex(metas)),
          "剪贴板用例索引写入成功");

    gw::ClipboardHistory history;
    Check(history.Start(nullptr, case_root.wstring()), "剪贴板历史按索引启动");
    Check(history.entries().size() == 2, "剪贴板索引条目全部加载");
    Check(history.entries()[0].preview == L"第一行预览" &&
              history.entries()[0].payload_path == L"txt_00000000000000a1.txt",
          "文本条目预览与相对负载名保持");
    Check(history.entries()[1].files == metas[1].files, "文件条目路径列表保持");
    Check(history.Remove(1), "按 id 移除剪贴板条目");
    Check(history.entries().size() == 1 && history.entries()[0].id == 2,
          "移除只影响目标条目");
    Check(!history.Remove(99), "移除不存在的条目返回失败");
    const std::uint64_t revision = history.revision();
    history.Clear();
    Check(history.entries().empty(), "清空后剪贴板条目集合为空");
    Check(history.revision() > revision, "清空递增剪贴板修订号");
    history.Stop();
}

// L2：索引被占用时剪贴板历史必须整体停用，且不得删除既有负载。
void TestClipboardHistoryProtectsUnreadableIndex(const std::filesystem::path& root) {
    const auto case_root = root / L"clip-unreadable";
    const auto dir = case_root / L"clipboard";
    std::filesystem::create_directories(dir);
    const auto payload = dir / L"txt_00000000000000b2.txt";
    TouchFile(payload);
    gw::ClipIndexEntry meta;
    meta.id = 1;
    meta.kind = gw::ClipKind::Text;
    meta.timestamp_ms = 1700000000000ull;
    meta.content_hash = 0x3333ull;
    meta.payload_path = L"txt_00000000000000b2.txt";
    meta.preview = L"预览";
    const auto index = dir / L"index.txt";
    Check(gw::store::WriteLines(index.wstring(), gw::SerializeClipboardIndex({meta})),
          "不可读剪贴板索引用例写入成功");
    HANDLE lock = CreateFileW(index.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(lock != INVALID_HANDLE_VALUE, "不可读剪贴板索引用例独占句柄打开成功");
    {
        gw::ClipboardHistory history;
        Check(!history.Start(nullptr, case_root.wstring()), "索引被占用时剪贴板历史不启用");
        Check(GetFileAttributesW(payload.c_str()) != INVALID_FILE_ATTRIBUTES,
              "索引被占用时不删除剪贴板负载");
    }
    if (lock != INVALID_HANDLE_VALUE) {
        CloseHandle(lock);
    }
}

// L2：截图库按索引恢复条目，移除/清空只作用于临时根内的文件。
void TestScreenshotStoreIndexLifecycle(const std::filesystem::path& root) {
    const auto case_root = root / L"shot-lifecycle";
    const auto dir = case_root / L"screenshots";
    std::filesystem::create_directories(dir);
    TouchFile(dir / L"shot_00000000deadbeef.png");
    gw::ScreenshotMeta meta;
    meta.id = 7;
    meta.captured_ms = 1700000000000ull;
    meta.pixel_hash = 0xdeadbeefull;
    meta.width = 1920;
    meta.height = 1080;
    meta.source = gw::ScreenshotSource::Clipboard;
    meta.file_name = L"shot_00000000deadbeef.png";
    Check(gw::store::WriteLines((dir / L"index.txt").wstring(),
                                gw::SerializeScreenshotIndex({meta})),
          "截图索引用例写入成功");

    const auto watch = root / L"shot-watch-lifecycle";
    std::filesystem::create_directories(watch);
    gw::ScreenshotStore store(watch.wstring());
    Check(store.Start(nullptr, case_root.wstring()), "截图库按索引启动");
    Check(store.entries().size() == 1 && store.entries()[0].meta.id == 7,
          "截图索引条目全部加载");
    Check(store.structureRevision() == 0, "加载不改变截图结构版本");
    Check(!store.Remove(99), "移除不存在的截图返回失败");
    Check(store.Remove(7), "按 id 移除截图条目");
    Check(store.entries().empty() && store.structureRevision() == 1,
          "移除后截图结构版本前进");
    const std::uint64_t generation = store.Generation();
    store.Clear();
    Check(store.Generation() == generation + 1, "清空递增截图代际");
    store.Stop();
}

// L3 冒烟：启动辅助与 --quit 无实例返回码；不创建任何可见窗口。
void TestStartupSmoke() {
    Check(gw::app_support::RemainingMs(0) == 0, "过期截止时刻剩余为零");
    const unsigned long long now = GetTickCount64();
    const unsigned remaining = gw::app_support::RemainingMs(now + 10000);
    Check(remaining > 0 && remaining <= 10000, "未来截止时刻返回剩余毫秒");
    const std::wstring module = gw::app_support::CurrentModulePath();
    Check(!module.empty(), "当前模块路径可解析");
    const std::wstring image = gw::app_support::ProcessImagePath(GetCurrentProcessId());
    Check(!image.empty() && gw::SameExecutablePath(image, module),
          "进程映像路径与模块路径一致");
    Check(gw::app_support::ProcessImagePath(0).empty(), "零进程号不查询映像路径");
    Check(gw::app_support::QuitMatchingInstances() == 0, "--quit 无同路径实例时返回 0");

    // 退出清理时机：拖出模态内只登记待办，收口后仅在退出仍有效时执行
    using gw::app_support::PlanExitCleanup;
    const gw::app_support::ExitCleanupPlan immediate = PlanExitCleanup(false, true);
    Check(immediate.run_now && !immediate.defer, "非拖出时退出清理立即执行");
    const gw::app_support::ExitCleanupPlan deferred = PlanExitCleanup(true, true);
    Check(!deferred.run_now && deferred.defer, "拖出模态内只登记退出清理待办");
    const gw::app_support::ExitCleanupPlan cancelled = PlanExitCleanup(false, false);
    Check(!cancelled.run_now && !cancelled.defer, "退出取消后不执行清理");
    const gw::app_support::ExitCleanupPlan drag_cancelled = PlanExitCleanup(true, false);
    Check(!drag_cancelled.run_now && drag_cancelled.defer,
          "拖出中取消仍只登记，收口时不再执行");
}

// T4.3：日志轮转边界、崩溃环形缓冲与转储写出；合成异常注入不终止测试进程。
void TestLogRotationAndCrashDump(const std::filesystem::path& root) {
    using namespace gw::log_internal;
    Check(!ShouldRotateLog(kLogFileLimitBytes - 1), "日志未到上限不轮转");
    Check(ShouldRotateLog(kLogFileLimitBytes), "日志到达 8MB 上限即轮转");
    Check(RotatedLogPath(L"logs\\glasswing.log", 0) == L"logs\\glasswing.log",
          "当前日志序号零保持原名");
    Check(RotatedLogPath(L"logs\\glasswing.log", 2) == L"logs\\glasswing.2.log",
          "历史日志按序号改名");

    const auto rotate_dir = root / L"log-rotate";
    std::filesystem::create_directories(rotate_dir);
    const std::wstring current = (rotate_dir / L"glasswing.log").wstring();
    Check(gw::store::WriteLines(current, {L"current"}), "轮转用例当前日志写入成功");
    Check(gw::store::WriteLines((rotate_dir / L"glasswing.1.log").wstring(), {L"old1"}),
          "轮转用例第一历史写入成功");
    Check(gw::store::WriteLines((rotate_dir / L"glasswing.2.log").wstring(), {L"old2"}),
          "轮转用例第二历史写入成功");
    Check(gw::store::WriteLines((rotate_dir / L"glasswing.4.log").wstring(), {L"old4"}),
          "轮转用例最旧历史写入成功");
    Check(RotateLogFiles(current, kLogFileMaxCount), "按上限执行日志轮转");
    Check(!std::filesystem::exists(rotate_dir / L"glasswing.log"), "轮转后当前文件被移走");
    Check(gw::store::ReadLines((rotate_dir / L"glasswing.1.log").wstring()).lines ==
              std::vector<std::wstring>{L"current"},
          "当前日志成为第一历史");
    Check(gw::store::ReadLines((rotate_dir / L"glasswing.2.log").wstring()).lines ==
              std::vector<std::wstring>{L"old1"},
          "历史日志依次后移一位");
    Check(gw::store::ReadLines((rotate_dir / L"glasswing.3.log").wstring()).lines ==
              std::vector<std::wstring>{L"old2"},
          "第二历史移动到第三位");
    Check(!std::filesystem::exists(rotate_dir / L"glasswing.4.log"), "最旧历史被丢弃");

    CrashRingBuffer ring;
    for (int i = 0; i < 205; ++i) {
        ring.Push("line" + std::to_string(i));
    }
    Check(ring.size() == kCrashRingLines, "崩溃环形缓冲封顶 200 条");
    const auto recent = ring.Snapshot();
    Check(recent.size() == kCrashRingLines && recent.front() == "line5" &&
              recent.back() == "line204",
          "环形缓冲淘汰最旧并保留最新");
    ring.Clear();
    Check(ring.size() == 0, "环形缓冲可清空");

    // 合成异常：走真实 MiniDumpWriteDump 路径，但由测试进程正常回收
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = 0xE0000001;
    record.ExceptionAddress = nullptr;
    EXCEPTION_POINTERS pointers{&record, &context};
    const auto crash_dir = root / L"log-crash";
    std::filesystem::create_directories(crash_dir);
    const std::wstring crash_log = (crash_dir / L"glasswing.log").wstring();
    Check(WriteCrashDump(crash_log, &pointers, recent), "合成故障写出崩溃转储");
    const std::wstring pid = std::to_wstring(GetCurrentProcessId());
    const auto dump_path = crash_dir / (L"crash-" + pid + L".dmp");
    Check(std::filesystem::exists(dump_path), "转储文件按 pid 命名");
    std::error_code size_error;
    Check(std::filesystem::file_size(dump_path, size_error) > 0 && !size_error,
          "转储文件非空");
    const auto crash_text =
        gw::store::ReadLines((crash_dir / (L"crash-" + pid + L".log")).wstring());
    Check(crash_text.status == gw::store::ReadStatus::Ok &&
              crash_text.lines.size() == recent.size(),
          "转储附带最近日志文本");

    // Initialize 启动前轮转：预置 8MB 文件后应移入历史并新建当前文件
    const auto init_dir = root / L"log-init";
    std::filesystem::create_directories(init_dir);
    const auto init_path = init_dir / L"glasswing.log";
    HANDLE oversized = CreateFileW(init_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(oversized != INVALID_HANDLE_VALUE, "预置超限日志创建成功");
    if (oversized != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER size{};
        size.QuadPart = static_cast<LONGLONG>(kLogFileLimitBytes);
        SetFilePointerEx(oversized, size, nullptr, FILE_BEGIN);
        SetEndOfFile(oversized);
        CloseHandle(oversized);
    }
    Check(gw::Log::Initialize(init_path.wstring()), "日志器按超限文件初始化");
    gw::Log::Info("probe");
    gw::Log::Shutdown();
    Check(std::filesystem::exists(init_dir / L"glasswing.1.log"),
          "初始化时超限日志进入历史");
    Check(std::filesystem::file_size(init_path, size_error) > 0 &&
              std::filesystem::file_size(init_path, size_error) < kLogFileLimitBytes,
          "初始化后当前日志从空开始");
}

// T4.6：会话缓存有界修剪与共享 WIC 工厂创建次数。
void TestBoundedSessionCaches() {
    std::map<int, std::uint64_t> stamps;
    for (int i = 0; i < 10; ++i) {
        stamps[i] = 1000 + static_cast<std::uint64_t>(i);
    }
    gw::TrimBoundedMap(&stamps, 4, [](std::uint64_t stamp) { return stamp; });
    Check(stamps.size() == 4, "有界会话缓存按容量修剪");
    Check(stamps.find(5) == stamps.end() && stamps.find(6) != stamps.end(),
          "修剪淘汰时间戳最旧条目");
    std::map<int, std::uint64_t> single;
    single[1] = 1;
    gw::TrimBoundedMap(&single, 4, [](std::uint64_t stamp) { return stamp; });
    Check(single.size() == 1, "未越界时不修剪");

    // 剪贴板 DIB 布局：BI_RGB 直读；BI_BITFIELDS 仅标准 BGRA 掩码可直读
    {
        std::vector<std::uint8_t> dib(sizeof(BITMAPINFOHEADER) + 12 + 16, 0);
        auto* header = reinterpret_cast<BITMAPINFOHEADER*>(dib.data());
        header->biSize = sizeof(BITMAPINFOHEADER);
        header->biWidth = 2;
        header->biHeight = 2;
        header->biPlanes = 1;
        header->biBitCount = 32;
        header->biCompression = BI_RGB;
        std::size_t dib_offset = 0;
        unsigned dib_bpp = 0;
        bool dib_alpha = true;
        Check(gw::image::DibPixelLayout(dib.data(), dib.size(), &dib_offset, &dib_bpp,
                                        &dib_alpha) &&
                  dib_offset == sizeof(BITMAPINFOHEADER) && dib_bpp == 4 && !dib_alpha,
              "BI_RGB 32 位 DIB 直读");
        header->biCompression = BI_BITFIELDS;
        auto* masks = reinterpret_cast<std::uint32_t*>(dib.data() + sizeof(BITMAPINFOHEADER));
        masks[0] = 0x00FF0000u;
        masks[1] = 0x0000FF00u;
        masks[2] = 0x000000FFu;
        Check(gw::image::DibPixelLayout(dib.data(), dib.size(), &dib_offset, &dib_bpp,
                                        &dib_alpha) &&
                  dib_offset == sizeof(BITMAPINFOHEADER) + 12 && dib_bpp == 4 && !dib_alpha,
              "标准 BGRA 掩码的 BI_BITFIELDS 可直读");
        masks[0] = 0x000000FFu;
        Check(!gw::image::DibPixelLayout(dib.data(), dib.size(), &dib_offset, &dib_bpp,
                                         &dib_alpha),
              "非标准通道掩码交由 PNG 通道");
    }

    const std::wstring missing =
        (std::filesystem::temp_directory_path() / L"gw-no-such-decode.png").wstring();
    const unsigned before = gw::image::WicFactoryCreationCount();
    gw::image::DecodeFile(missing, 64);
    const unsigned after_first = gw::image::WicFactoryCreationCount();
    gw::image::DecodeFile(missing, 64);
    const unsigned after_second = gw::image::WicFactoryCreationCount();
    Check(after_first == before || after_first == before + 1, "WIC 工厂按需创建");
    Check(after_second == after_first, "重复解码复用同一 WIC 工厂");
}

// T4.7：假异步源验证媒体等待预算：超时取消、完成取值、空输出拒绝。
struct FakeAsyncSource {
    bool completes{false};
    bool failed{false};
    int waits{0};
    int cancels{0};
    int value{7};
    winrt::Windows::Foundation::AsyncStatus wait_for(std::chrono::milliseconds) {
        ++waits;
        if (completes) {
            return winrt::Windows::Foundation::AsyncStatus::Completed;
        }
        return failed ? winrt::Windows::Foundation::AsyncStatus::Error
                      : winrt::Windows::Foundation::AsyncStatus::Started;
    }
    int GetResults() const { return value; }
    void Cancel() { ++cancels; }
};

void TestMediaAsyncBudget() {
    FakeAsyncSource timeout_source;
    int result = -1;
    Check(!gw::media::AwaitWithBudgetFor(timeout_source, std::chrono::milliseconds(10),
                                         std::chrono::milliseconds(1), &result),
          "假异步源超时返回失败");
    Check(timeout_source.cancels == 1, "超时后取消一次异步操作");
    Check(timeout_source.waits >= 1, "超时前至少等待一个切片");

    FakeAsyncSource done_source;
    done_source.completes = true;
    done_source.value = 42;
    Check(gw::media::AwaitWithBudgetFor(done_source, std::chrono::milliseconds(10),
                                       std::chrono::milliseconds(1), &result) &&
              result == 42,
          "假异步源完成时取出结果");
    Check(done_source.cancels == 0, "完成路径不取消异步操作");
    int* no_output = nullptr;
    Check(!gw::media::AwaitWithBudgetFor(done_source, std::chrono::milliseconds(10),
                                         std::chrono::milliseconds(1), no_output),
          "空输出参数被拒绝");

    FakeAsyncSource failed_source;
    failed_source.failed = true;
    Check(!gw::media::AwaitWithBudgetFor(failed_source, std::chrono::milliseconds(10),
                                         std::chrono::milliseconds(1), &result),
          "异步源已失败时立即返回");
    Check(failed_source.cancels == 0, "已失败的操作不重复取消");
}

// T4.8：假时钟推进统计兜底采样次数：状态稳定后退避到 5 秒，变化立即回到 1 秒。
void TestImmersiveFallbackSchedule() {
    using gw::immersive::NextFallbackIntervalMs;
    Check(NextFallbackIntervalMs(0) == 1000, "首帧兜底间隔为 1 秒");
    Check(NextFallbackIntervalMs(2) == 2000, "两次稳定后退避到 2 秒");
    Check(NextFallbackIntervalMs(5) == 5000, "五次稳定后退避到 5 秒");
    Check(NextFallbackIntervalMs(100) == 5000, "兜底间隔上限为 5 秒");

    std::uint64_t now = 0;
    std::uint64_t stable = 0;
    int samples = 0;
    while (now < 12000) {
        now += NextFallbackIntervalMs(stable);
        ++samples;
        ++stable;
    }
    Check(samples == 6, "稳定场景 12 秒仅采样 6 次");
    Check(samples < 12, "稳定场景兜底采样显著降频");
    stable = 0;
    Check(NextFallbackIntervalMs(stable) == 1000, "状态变化后立即恢复 1 秒兜底");
}

// T4.9：假宿主持有菜单回调，控制器销毁或令牌撤销后迟到命令必须安全丢弃。
void TestMenuLifetimeToken() {
    std::function<void(int)> select;
    int applied = 0;
    {
        gw::LifetimeGuard guard;
        const auto token = guard.token();
        select = [&applied, token](int command) {
            if (!gw::TokenAlive(token)) {
                return;
            }
            applied += command;
        };
        select(2);
        Check(applied == 2, "宿主存活时菜单回调生效");
        guard.Revoke();
        select(3);
        Check(applied == 2, "令牌撤销后菜单回调不生效");
    }
    select(4);
    Check(applied == 2, "控制器销毁后迟到回调安全忽略");
    gw::LifetimeGuard other;
    Check(gw::TokenAlive(other.token()), "新建生命周期令牌默认有效");
    other.Revoke();
    Check(!gw::TokenAlive(other.token()), "撤销后生命周期令牌失效");
    Check(!gw::TokenAlive(std::weak_ptr<std::atomic<bool>>()), "空令牌视为失效");

    // 清理全部的清空确认：不可逆动作首击只布防，再次激活才执行；
    // 普通项或已确认项直接执行
    using gw::DecideMenuItemActivation;
    using gw::MenuItemActivation;
    Check(DecideMenuItemActivation(true, false) == MenuItemActivation::ArmConfirmation,
          "不可逆动作首次激活只布防确认");
    Check(DecideMenuItemActivation(true, true) == MenuItemActivation::Execute,
          "确认后再次激活执行");
    Check(DecideMenuItemActivation(false, false) == MenuItemActivation::Execute,
          "普通项不进入确认态");
    Check(DecideMenuItemActivation(false, true) == MenuItemActivation::Execute,
          "普通项不受确认标记影响");
}

// T4.10：主题菜单表与命令分发一一对应，单选范围连续。
void TestThemeMenuTable() {
    Check(std::size(gw::kThemeMenuEntries) == 4, "主题菜单表覆盖全部主题");
    Check(gw::kThemeMenuCommandLast - gw::kThemeMenuCommandFirst + 1 ==
              static_cast<int>(std::size(gw::kThemeMenuEntries)),
          "主题命令连续且与表项一一对应");
    for (const gw::ThemeMenuEntry& entry : gw::kThemeMenuEntries) {
        Check(gw::ThemeKindForCommand(entry.command) == entry.kind, "命令反查主题一致");
        Check(gw::ThemeCommandForKind(entry.kind) == entry.command, "主题反查命令一致");
    }
    Check(gw::ThemeKindForCommand(0) == gw::ThemeKind::Glass, "未知命令回退默认主题");
    Check(gw::ThemeCommandForKind(gw::ThemeKind::Glass) == gw::kTrayCommandThemeGlass,
          "玻璃主题使用固定命令");
    // 托盘重建后命令仍有效：基础命令固定且与主题区间不重叠，重建菜单不会误分发
    Check(gw::kTrayCommandIsland < gw::kTrayCommandDock &&
              gw::kTrayCommandDock < gw::kTrayCommandAutostart &&
              gw::kTrayCommandAutostart < gw::kTrayCommandExit,
          "托盘基础命令保持固定且唯一");
    Check(gw::kTrayCommandExit < gw::kThemeMenuCommandFirst,
          "主题命令区间与基础命令不重叠");
}

void TestMediaTimeline() {
    gw::MediaSnapshot snapshot;
    snapshot.available = true;
    snapshot.duration_seconds = 200.0;
    snapshot.position_seconds = 10.0;
    snapshot.playback_rate = 1.0;
    snapshot.captured_ms = 1000;
    CheckNear(static_cast<float>(gw::ProjectMediaPosition(snapshot, false, 9000)),
              10.0f, 0.001f, "暂停时进度冻结在快照值");
    CheckNear(static_cast<float>(gw::ProjectMediaPosition(snapshot, true, 5000)),
              14.0f, 0.001f, "播放时按捕获时刻外推进度");
    snapshot.playback_rate = 2.0;
    CheckNear(static_cast<float>(gw::ProjectMediaPosition(snapshot, true, 5000)),
              18.0f, 0.001f, "倍速播放按速率外推");
    CheckNear(static_cast<float>(gw::ProjectMediaPosition(snapshot, true, 100000000)),
              200.0f, 0.001f, "外推结果夹在曲目时长内");
    snapshot.captured_ms = 10000;
    CheckNear(static_cast<float>(gw::ProjectMediaPosition(snapshot, true, 5000)),
              10.0f, 0.001f, "时钟回跳时不倒退进度");
    snapshot.duration_seconds = 0.0;
    CheckNear(static_cast<float>(gw::ProjectMediaPosition(snapshot, true, 5000)),
              0.0f, 0.001f, "无时长时不产生越界进度");
}

void TestMediaSnapshotPolicy() {
    gw::MediaSnapshot base;
    base.available = true;
    base.playing = true;
    base.can_toggle = true;
    base.can_previous = true;
    base.can_next = true;
    base.can_seek = true;
    base.title = L"不哭";
    base.artist = L"王心凌";
    base.source_app = L"Microsoft.ZuneMusic";
    base.duration_seconds = 200.0;
    base.position_seconds = 30.0;
    base.playback_rate = 1.0;
    base.captured_ms = 1000;

    gw::MediaSnapshot same = base;
    same.position_seconds = 180.0;
    same.captured_ms = 9000;
    Check(gw::MediaSnapshotSameContent(base, same), "位置与捕获时刻不触发内容发布");

    gw::MediaSnapshot changed = base;
    changed.title = L"下一页";
    Check(!gw::MediaSnapshotSameContent(base, changed), "标题变化视为内容变化");
    changed = base;
    changed.artist = L"未知";
    Check(!gw::MediaSnapshotSameContent(base, changed), "歌手变化视为内容变化");
    changed = base;
    changed.source_app = L"Spotify";
    Check(!gw::MediaSnapshotSameContent(base, changed), "来源应用变化视为内容变化");
    changed = base;
    changed.playing = false;
    Check(!gw::MediaSnapshotSameContent(base, changed), "播放态变化视为内容变化");
    changed = base;
    changed.can_next = false;
    Check(!gw::MediaSnapshotSameContent(base, changed), "可用控制变化视为内容变化");
    changed = base;
    changed.available = false;
    Check(!gw::MediaSnapshotSameContent(base, changed), "可用性变化视为内容变化");
    changed = base;
    changed.playback_rate = 1.5;
    Check(!gw::MediaSnapshotSameContent(base, changed), "变速播放必须重新发布");
    changed = base;
    changed.duration_seconds = 201.0;
    Check(!gw::MediaSnapshotSameContent(base, changed), "时长变化超过阈值必须重新发布");
    changed = base;
    changed.duration_seconds = 200.2;
    Check(gw::MediaSnapshotSameContent(base, changed), "时长微差视为同一曲目");

    const gw::ImageRef artwork_a = gw::MakeImageRef(1, 1, std::vector<std::uint8_t>(4, 0), 11);
    const gw::ImageRef artwork_b = gw::MakeImageRef(1, 1, std::vector<std::uint8_t>(4, 0), 12);
    Check(artwork_a != nullptr && artwork_b != nullptr, "构造测试封面");
    gw::MediaSnapshot with_art = base;
    with_art.artwork = artwork_a;
    gw::MediaSnapshot with_same_art = base;
    with_same_art.artwork = artwork_a;
    gw::MediaSnapshot with_other_art = base;
    with_other_art.artwork = artwork_b;
    Check(gw::MediaSnapshotSameContent(with_art, with_same_art), "同一封面引用视为同内容");
    Check(!gw::MediaSnapshotSameContent(with_art, with_other_art), "封面身份变化视为内容变化");
    Check(!gw::MediaSnapshotSameContent(base, with_art), "封面从无到有视为内容变化");

    gw::MediaArtworkDecision artwork_plan = gw::PlanArtworkRefresh(true, false, true, false);
    Check(artwork_plan.clear_cached && artwork_plan.reload, "签名变化清空缓存并重载封面");
    artwork_plan = gw::PlanArtworkRefresh(false, true, true, false);
    Check(artwork_plan.clear_cached && artwork_plan.reload, "会话变化清空缓存并重载封面");
    artwork_plan = gw::PlanArtworkRefresh(false, false, true, false);
    Check(!artwork_plan.clear_cached && !artwork_plan.reload, "同曲同会话沿用缓存封面");
    artwork_plan = gw::PlanArtworkRefresh(false, false, false, true);
    Check(!artwork_plan.clear_cached && artwork_plan.reload, "无封面且冷却到期只重试加载");
    artwork_plan = gw::PlanArtworkRefresh(false, false, true, true);
    Check(!artwork_plan.clear_cached && !artwork_plan.reload, "已有封面不因冷却重试");
    artwork_plan = gw::PlanArtworkRefresh(false, false, false, false);
    Check(!artwork_plan.clear_cached && !artwork_plan.reload, "无封面未到冷却不重试");

    // 元数据失败是否沿用上一份展示：仅当上一份在场、来源一致且确有标题时继承
    Check(gw::CanCarryPreviousMedia(true, true, true), "同源有效标题允许沿用上一份媒体");
    Check(!gw::CanCarryPreviousMedia(false, true, true), "上一份不在场不得沿用");
    Check(!gw::CanCarryPreviousMedia(true, false, true), "来源不同不得沿用");
    Check(!gw::CanCarryPreviousMedia(true, true, false), "上一份无标题不得沿用");
}

void TestMediaSubscriptionPolicy() {
    Check(gw::SubscriptionRetryDue(0, 0), "无失败记录时立即允许订阅");
    Check(!gw::SubscriptionRetryDue(1000, 2000), "冷却期内不再尝试订阅");
    Check(gw::SubscriptionRetryDue(2000, 2000), "冷却到期允许补挂");
    Check(gw::SubscriptionRetryDue(5000, 2000), "冷却过期后继续允许重试");

    // 事件种类：只有约定的传输态取值才降级为轻量采集，未知取值按完整事件处理
    Check(gw::MediaEventKindFromWparam(0) == gw::MediaEventKind::Full,
          "完整事件默认走完整采集");
    Check(gw::MediaEventKindFromWparam(1) == gw::MediaEventKind::Transport,
          "时间轴事件只回读传输态");
    Check(gw::MediaEventKindFromWparam(7) == gw::MediaEventKind::Full,
          "未知种类退化为完整采集");
    // 合并窗口：完整事件优先，避免标题与封面落后于传输态变化
    Check(gw::MergeMediaEventKind(gw::MediaEventKind::Transport,
                                  gw::MediaEventKind::Full) == gw::MediaEventKind::Full,
          "后到的完整事件提升合并结果");
    Check(gw::MergeMediaEventKind(gw::MediaEventKind::Full,
                                  gw::MediaEventKind::Transport) == gw::MediaEventKind::Full,
          "已排队的完整事件不被传输态覆盖");
    Check(gw::MergeMediaEventKind(gw::MediaEventKind::Transport,
                                  gw::MediaEventKind::Transport) ==
              gw::MediaEventKind::Transport,
          "连续传输态事件保持轻量采集");

    // 自愈延迟夹取：服务给出的建议值必须落在定时器可承受区间内
    Check(gw::ClampRecoverDelayMs(0, 1000, 60000) == 1000, "过短的自愈延迟抬到下限");
    Check(gw::ClampRecoverDelayMs(15000, 1000, 60000) == 15000, "合法延迟原样保留");
    Check(gw::ClampRecoverDelayMs(500000, 1000, 60000) == 60000, "过长延迟压到上限");
    Check(gw::ClampRecoverDelayMs(9000, 5000, 2000) == 5000, "上下界倒置时退化为下限");

    // 传输态刷新升级条件：有待执行完整刷新或没有可用快照时必须升级为完整采集
    Check(gw::TransportRefreshNeedsFull(false, false), "无快照时传输态刷新必须升级为完整采集");
    Check(!gw::TransportRefreshNeedsFull(false, true), "有快照且无完整意图时保持轻量采集");
    Check(gw::TransportRefreshNeedsFull(true, true), "存在完整刷新意图时必须升级");
    Check(gw::TransportRefreshNeedsFull(true, false), "完整意图与缺快照同时成立时升级");
}

void TestIconRetryPolicy() {
    Check(gw::IconRetryDelayMs(0) == 0, "无失败不产生退避延迟");
    Check(gw::IconRetryDelayMs(1) == gw::kIconRetryInitialMs, "首次失败按初始延迟退避");
    Check(gw::IconRetryDelayMs(2) == gw::kIconRetryInitialMs * 2, "第二次失败延迟翻倍");
    Check(gw::IconRetryDelayMs(3) == gw::kIconRetryInitialMs * 4, "第三次失败继续翻倍");
    Check(gw::IconRetryDelayMs(5) == 32000, "第五次失败延迟为 32 秒");
    Check(gw::IconRetryDelayMs(6) == gw::kIconRetryMaxMs, "第六次失败到达 60 秒上限");
    Check(gw::IconRetryDelayMs(30) == gw::kIconRetryMaxMs, "更多失败次数保持 60 秒封顶");

    gw::IconRetryState retry;
    Check(retry.Due(0), "初始状态允许立即提交");
    retry.OnExtractionFailed(1000);
    Check(retry.failures == 1 && retry.next_due_ms == 3000, "真实失败提升退避并记录到期时刻");
    Check(!retry.Due(2999) && retry.Due(3000), "退避到期前后判定正确");
    retry.OnDeferred(5000);
    Check(retry.failures == 1 && retry.next_due_ms == 5000, "队列背压不抬高失败次数");
    retry.OnExtractionFailed(6000);
    Check(retry.failures == 2 && retry.next_due_ms == 10000, "连续失败按次数累加退避");
    retry.OnSucceeded();
    Check(retry.failures == 0 && retry.next_due_ms == 0 && retry.Due(0),
          "提取成功清零退避并恢复立即提交");
}

void TestIslandLayout() {
    const gw::IslandMetrics compact = gw::MetricsFor(gw::IslandState::Compact);
    const gw::IslandMetrics peek = gw::MetricsFor(gw::IslandState::Peek);
    const gw::IslandMetrics expanded = gw::MetricsFor(gw::IslandState::Expanded);
    Check(compact.width < peek.width && peek.width < expanded.width,
          "三态宽度递增");
    Check(compact.height < peek.height && peek.height < expanded.height,
          "三态高度递增");

    const gw::IslandMetrics middle =
        gw::InterpolateMetrics(compact, expanded, 0.5f);
    CheckNear(middle.width, (compact.width + expanded.width) * 0.5f, 0.01f,
              "形变宽度插值");
    CheckNear(middle.radius, (compact.radius + expanded.radius) * 0.5f, 0.01f,
              "形变圆角插值");

    const gw::IslandLayout media = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Media, expanded.width, expanded.height, 2);
    Check(media.play.width() > 0.0f && media.progress_track.width() > 0.0f, "媒体控件布局有效");
    const gw::IslandLayout clipboard = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Clipboard, expanded.width, expanded.height, 2);
    Check(clipboard.visible_rows >= 3, "剪贴板至少可见三行");
    const gw::IslandLayout screenshots = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Screenshots, expanded.width,
        expanded.height, 2);
    Check(screenshots.visible_rows >= 3, "截图至少可见三行");
    Check(screenshots.tab[3].right <= screenshots.content.right - 14.0f + 0.01f,
          "四枚页签全部位于内容区内");
    for (int i = 1; i < gw::kIslandTabCount; ++i) {
        Check(screenshots.tab[i].left > screenshots.tab[i - 1].right,
              "页签之间保持间隙且顺序递增");
    }
    const gw::IslandLayout files = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Files, expanded.width, expanded.height, 0);
    Check(files.drop_zone.width() > 0.0f, "空暂存显示拖放区");
    Check(media.previous.right < media.play.left && media.next.left > media.play.right,
          "媒体控制按钮互不重叠");

    // 面板内标题策略：固定单行省略号裁剪；标题带与页签、进度、播放控件全部不相交，
    // 长标题只在标题带内收束，不可能遮挡任何按钮
    Check(gw::kPanelTitleSingleLineEllipsis, "面板内标题采用单行省略号裁剪");
    const auto overlaps = [](const gw::RectF& left, const gw::RectF& right) {
        return left.left < right.right && right.left < left.right &&
               left.top < right.bottom && right.top < left.bottom;
    };
    CheckNear(media.title.height(), 26.0f, 0.01f, "媒体标题带为单行高度");
    for (int i = 0; i < gw::kIslandTabCount; ++i) {
        Check(!overlaps(media.title, media.tab[i]), "媒体标题带不与页签相交");
    }
    Check(!overlaps(media.title, media.progress_hit), "媒体标题带不与进度条相交");
    Check(!overlaps(media.title, media.play), "媒体标题带不与播放键相交");
    Check(!overlaps(media.title, media.previous), "媒体标题带不与上一首相交");
    Check(!overlaps(media.title, media.next), "媒体标题带不与下一首相交");
    // 宽度扫描：任意面板宽度下标题带仍位于内容区内、页签下方且不压任何控件
    for (float width = 300.0f; width <= 720.0f; width += 20.0f) {
        const gw::IslandLayout panel = gw::ComputeLayout(
            gw::IslandState::Expanded, gw::IslandTab::Media, width, expanded.height, 0);
        Check(panel.title.left >= panel.content.left - 0.01f &&
                  panel.title.right <= panel.content.right + 0.01f,
              "标题带横向不越出内容区");
        Check(panel.title.top > panel.segmented.bottom, "标题带位于页签行下方");
        Check(panel.title.bottom <= panel.play.top, "标题带位于播放控件上方");
        for (int i = 0; i < gw::kIslandTabCount; ++i) {
            Check(!overlaps(panel.title, panel.tab[i]), "扫描宽度下标题带不压页签");
        }
        Check(!overlaps(panel.title, panel.progress_hit) &&
                  !overlaps(panel.title, panel.play) &&
                  !overlaps(panel.title, panel.previous) &&
                  !overlaps(panel.title, panel.next),
              "扫描宽度下标题带不压任何控件");
    }

    const gw::RectF row = gw::ListRowRect(clipboard, 1, 10.0f);
    CheckNear(row.top, clipboard.list.top + (clipboard.row_height + clipboard.row_gap) - 10.0f,
              0.01f, "列表行滚动偏移");

    // 媒体条：封面接管徽记槽，标题左轴固定贴在身份槽右侧，不随封面出现/消失移动
    const gw::PeekMediaLayout compact_media =
        gw::ComputePeekMediaLayout(0.0f, compact.width, compact.height);
    CheckNear(compact_media.title.left, 48.0f, 0.01f, "常驻标题固定贴到身份槽右侧");
    Check(compact_media.title.width() >= 75.0f - 0.01f, "常驻标题带不少于 75dip");
    Check(compact_media.title.right <= compact_media.indicator.left - 6.0f,
          "常驻标题带不侵入播放态指示");

    const gw::PeekMediaLayout peek_media =
        gw::ComputePeekMediaLayout(1.0f, peek.width, peek.height);
    CheckNear(peek_media.title.left, 50.0f, 0.01f, "速览标题固定贴到身份槽右侧");
    Check(peek_media.title.width() >= 228.0f - 0.01f, "速览标题带不少于 228dip");
    Check(peek_media.title.right <= gw::HoverPlayButton(peek).left - 6.0f,
          "速览标题带不侵入播放键");

    // 滚动窗口由两侧实体承接：进场贴住频谱或播放键、退场贴住身份槽右缘，
    // 静止前缀与静态标题左轴一致，滚动文字不再从悬空玻璃里裁切进出
    CheckNear(compact_media.marquee.left, 36.0f, 0.01f, "常驻滚动窗口左界贴住身份槽");
    CheckNear(compact_media.marquee.right, compact_media.indicator.left, 0.01f,
              "常驻滚动窗口右界贴住频谱指示");
    CheckNear(compact_media.marquee_lead, 12.0f, 0.01f, "常驻静止前缀与静态标题对齐");
    CheckNear(compact_media.marquee.top, compact_media.title.top, 0.01f,
              "滚动窗口与标题带同高");
    CheckNear(peek_media.marquee.left, 38.0f, 0.01f, "速览滚动窗口左界贴住身份槽");
    CheckNear(peek_media.marquee.right, peek_media.play_button.left, 0.01f,
              "速览滚动窗口右界贴住播放键");
    CheckNear(peek_media.marquee_lead, 12.0f, 0.01f, "速览静止前缀与静态标题对齐");
    Check(peek_media.marquee.width() > peek_media.title.width(),
          "滚动窗口宽于静态标题带");

    Check(gw::FormatDuration(65.0) == L"1:05", "时长格式化");
    Check(gw::FormatDuration(0.0) == L"0:00", "零时长格式化");
    Check(gw::FormatDuration(-3.0) == L"0:00", "负时长归零");

    // 主屏快照定位：切屏后重新居中，顶部避让原生任务栏，隐藏只保留边缘条
    const RECT primary{0, 0, 1920, 1080};
    const RECT compact_rect =
        gw::ComputeIslandWindowRect(primary, 0, 96, compact, 0.0f);
    Check((compact_rect.left + compact_rect.right) / 2 == 960,
          "灵动岛水平居中于主屏");
    Check(compact_rect.top > primary.top, "灵动岛顶部保留固定间距");
    const RECT bar_rect = gw::ComputeIslandWindowRect(primary, 48, 96, compact, 0.0f);
    Check(bar_rect.top == compact_rect.top + 48, "原生任务栏厚度整体下移避让");
    const RECT secondary{1920, 0, 3840, 1440};
    const RECT secondary_rect =
        gw::ComputeIslandWindowRect(secondary, 0, 96, compact, 0.0f);
    Check((secondary_rect.left + secondary_rect.right) / 2 == 2880,
          "切到副屏后水平居中于新主屏");
    Check(secondary_rect.left >= secondary.left &&
              secondary_rect.right <= secondary.right,
          "副屏窗口不越出主屏边界");
    const RECT hidpi_rect = gw::ComputeIslandWindowRect(primary, 0, 144, compact, 0.0f);
    Check(std::abs((hidpi_rect.right - hidpi_rect.left) * 2 -
                   (compact_rect.right - compact_rect.left) * 3) <= 2,
          "150% DPI 下窗口宽度按物理像素放大");
    const RECT hidden_rect = gw::ComputeIslandWindowRect(primary, 0, 96, compact, 1.0f);
    Check(hidden_rect.top < primary.top && hidden_rect.bottom > primary.top &&
              hidden_rect.bottom <= primary.top + 12,
          "完全收起时只保留顶部边缘条");
}

void TestMediaSource() {
    using gw::MediaSecondaryLabel;
    using gw::MediaSourceDisplayName;
    Check(MediaSourceDisplayName(L"MSEdge") == L"Microsoft Edge", "浏览器来源映射");
    Check(MediaSourceDisplayName(
              L"Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic") == L"媒体播放器",
          "系统播放器包族来源映射");
    Check(MediaSourceDisplayName(L"chrome.exe") == L"Google Chrome", "可执行名来源映射");
    Check(MediaSourceDisplayName(L"").empty(), "空来源返回空串");
    Check(MediaSourceDisplayName(L"Contoso.Player_8wekyb3d8bbwe!App") == L"Player",
          "未知来源按包族规则清理");
    Check(MediaSourceDisplayName(L"SomeTray.exe") == L"SomeTray", "未知来源去扩展名");
    // 未打包应用的 AUMID 可能是 exe 名或完整路径：只取文件名，不按路径里的下划线截断
    Check(MediaSourceDisplayName(L"C:\\Program Files\\my_music\\app.exe") == L"app",
          "路径形态来源先取文件名");
    Check(MediaSourceDisplayName(L"D:\\tools.v2\\my_app\\player.exe") == L"player",
          "路径含点与下划线不影响文件名");
    Check(MediaSourceDisplayName(L"my_music_player.exe") == L"my_music_player",
          "带下划线的可执行名不被截断");
    Check(MediaSourceDisplayName(L"C:").empty(), "路径分量不产生来源名");
    Check(MediaSecondaryLabel(L"", L"C:\\Program Files\\my_music\\app.exe") == L"app",
          "路径来源只把文件名交给副标题");

    Check(MediaSecondaryLabel(L"王心凌", L"MSEdge") == L"王心凌", "有歌手时优先歌手");
    Check(MediaSecondaryLabel(L"", L"MSEdge") == L"Microsoft Edge",
          "缺歌手时回退来源应用");
    Check(MediaSecondaryLabel(L"", L"") == L"系统媒体", "无来源时回退系统媒体");
}

void TestIdleHideDecision() {
    // 播放期常驻：无论闲置多久都不收起，并持续复位闲置期
    gw::IdleHideDecision decision = gw::EvaluateIdleHide(true, true, false, 3600.0);
    Check(!decision.hide && decision.reset_idle, "播放中永不自动收起并复位闲置期");
    decision = gw::EvaluateIdleHide(true, true, true, 3600.0);
    Check(!decision.hide && decision.reset_idle, "播放中已收起态也不重复收起");

    // 界面阻断条件：只复位，不收起
    decision = gw::EvaluateIdleHide(false, false, false, 3600.0);
    Check(!decision.hide && decision.reset_idle, "界面阻断只复位闲置期");

    // 暂停态按统一阈值裁决
    decision = gw::EvaluateIdleHide(false, true, false, 4.9);
    Check(!decision.hide && !decision.reset_idle, "未到阈值不收起也不复位");
    decision = gw::EvaluateIdleHide(false, true, false, 5.0);
    Check(decision.hide, "达到阈值收起");
    decision = gw::EvaluateIdleHide(false, true, true, 3600.0);
    Check(!decision.hide && !decision.reset_idle, "已收起态不重复收起也不复位");

    // 播放判定优先于界面阻断与已收起：任何组合下都不得收起
    for (int mask = 0; mask < 8; ++mask) {
        const bool can_auto_hide = (mask & 1) != 0;
        const bool already_hidden = (mask & 2) != 0;
        const double idle = (mask & 4) != 0 ? 3600.0 : 0.0;
        Check(!gw::EvaluateIdleHide(true, can_auto_hide, already_hidden, idle).hide,
              "播放中任意界面状态都不收起");
    }
}

void TestMediaPresenceTransition() {
    // 徽记锚点只由形态决定：媒体出现/消失不改变屏幕坐标
    const gw::PeekBrandLayout compact_brand = gw::ComputePeekBrandLayout(0.0f);
    const gw::PeekBrandLayout peek_brand = gw::ComputePeekBrandLayout(1.0f);
    CheckNear(compact_brand.x, peek_brand.x, 0.001f, "徽记锚点与形态插值无关");
    CheckNear(compact_brand.x, 18.0f, 0.001f, "徽记锚点固定为窗口内边距加 14");
    CheckNear(compact_brand.size, 18.0f, 0.001f, "胶囊徽记尺寸");
    CheckNear(peek_brand.size, 20.0f, 0.001f, "速览徽记尺寸");

    // 在场交接：无旧内容直接淡入；有旧内容时两段不重叠
    CheckNear(gw::MediaPresenceAlpha(0.0f, false), 0.0f, 0.001f, "胶囊媒体起点透明");
    CheckNear(gw::MediaPresenceAlpha(1.0f, false), 1.0f, 0.001f, "胶囊媒体终点完整");
    CheckNear(gw::MediaPresenceAlpha(0.82f, false), 1.0f, 0.001f, "胶囊媒体淡入完成点");
    CheckNear(gw::MediaPresenceAlpha(0.39f, true), 0.0f, 0.001f, "交接期媒体尚未入场");
    CheckNear(gw::MediaPresenceAlpha(0.96f, true), 1.0f, 0.001f, "交接期媒体完成入场");
    CheckNear(gw::AmbientPresenceAlpha(0.0f), 1.0f, 0.001f, "旧内容起点完整");
    CheckNear(gw::AmbientPresenceAlpha(0.34f), 0.0f, 0.001f, "旧内容退场完成点");
    Check(gw::AmbientPresenceAlpha(0.17f) > 0.0f && gw::AmbientPresenceAlpha(0.17f) < 1.0f,
          "旧内容退场连续");
    Check(gw::MediaPresenceAlpha(0.37f, true) <= 0.001f &&
              gw::AmbientPresenceAlpha(0.37f) <= 0.001f,
          "交接窗口内两族内容不叠画");

    // 换曲交叉淡化：旧内容先退场、新内容后入场
    CheckNear(gw::MediaSwapOutAlpha(0.0f), 1.0f, 0.001f, "换曲旧内容起点完整");
    CheckNear(gw::MediaSwapInAlpha(0.0f), 0.0f, 0.001f, "换曲新内容起点透明");
    CheckNear(gw::MediaSwapOutAlpha(0.42f), 0.0f, 0.001f, "换曲旧内容退场完成点");
    CheckNear(gw::MediaSwapInAlpha(0.42f), 0.0f, 0.001f, "换曲新内容尚未入场");
    CheckNear(gw::MediaSwapOutAlpha(1.0f), 0.0f, 0.001f, "换曲旧内容终点透明");
    CheckNear(gw::MediaSwapInAlpha(1.0f), 1.0f, 0.001f, "换曲新内容终点完整");

    // 曲目身份只看标题/歌手/来源，封面由身份槽接管相位负责
    gw::MediaSnapshot first;
    first.available = true;
    first.title = L"第一首";
    first.artist = L"歌手";
    first.source_app = L"app";
    gw::MediaSnapshot second = first;
    Check(!gw::MediaContentIdentityChanged(first, second), "同曲目不触发内容交接");
    second.title = L"第二首";
    Check(gw::MediaContentIdentityChanged(first, second), "标题变化触发内容交接");
    second = first;
    second.artist = L"另一位歌手";
    Check(gw::MediaContentIdentityChanged(first, second), "歌手变化触发内容交接");
    second = first;
    second.source_app = L"another";
    Check(gw::MediaContentIdentityChanged(first, second), "来源变化触发内容交接");
    second = first;
    second.available = false;
    Check(!gw::MediaContentIdentityChanged(first, second), "可用性变化不触发内容交接");
}

void TestMarqueeStrip() {
    // 周期推导：周期 = 实测文字宽 + 间隔，条带容纳三份同相内容，时长由速度推导
    Check(gw::kMarqueeStripCopies == 3, "条带表面容纳三份同相内容");
    const gw::MarqueeStripGeometry geometry =
        gw::ComputeMarqueeStripGeometry(200.0f, 26.0f, 28.0f);
    CheckNear(geometry.cycle_dip, 228.0f, 0.001f, "轮播周期等于文字宽加间隔");
    CheckNear(geometry.strip_width_dip, 684.0f, 0.001f, "条带表面宽度为三份周期");
    CheckNear(gw::ComputeMarqueeStripGeometry(0.0f, 26.0f, 28.0f).strip_width_dip, 84.0f,
              0.001f, "零文字宽时条带表面宽度为三份间隔");
    CheckNear(geometry.duration_seconds, 228.0f / 26.0f, 0.001f, "周期时长由速度推导");
    const gw::MarqueeStripGeometry slower =
        gw::ComputeMarqueeStripGeometry(200.0f, 13.0f, 28.0f);
    CheckNear(slower.duration_seconds, geometry.duration_seconds * 2.0f, 0.001f,
              "时长与速度成反比");
    Check(gw::ComputeMarqueeStripGeometry(200.0f, 0.0f, 28.0f).duration_seconds == 0.0f,
          "零速度不产生时长");
    CheckNear(gw::ComputeMarqueeStripGeometry(-5.0f, 26.0f, 28.0f).cycle_dip, 28.0f, 0.001f,
              "负文字宽按零处理");
    CheckNear(gw::ComputeMarqueeStripGeometry(200.0f, 26.0f, -3.0f).cycle_dip, 200.0f, 0.001f,
              "负间隔按零处理");

    // 两端固定淡出：alpha 0 → 1 → 1 → 0，视口两端连续归零，
    // 中间保留实心可读区；退化羽化只能回落静态，不能变成二值硬裁。
    const gw::MarqueeFadeStops fade = gw::ComputeMarqueeFadeStops(200.0f, 10.0f);
    CheckNear(fade.offset[1], 0.05f, 1e-4f, "淡出起点按视口宽归一");
    CheckNear(fade.offset[2], 0.95f, 1e-4f, "淡出终点与起点对称");
    CheckNear(fade.alpha[0], 0.0f, 1e-4f, "视口左端完全透明");
    CheckNear(fade.alpha[1], 1.0f, 1e-4f, "左侧淡出后进入实心区");
    CheckNear(fade.alpha[2], 1.0f, 1e-4f, "实心区持续到右侧淡出前");
    CheckNear(fade.alpha[3], 0.0f, 1e-4f, "视口右端完全透明");
    const gw::MarqueeFadeStops narrow = gw::ComputeMarqueeFadeStops(20.0f, 10.0f);
    CheckNear(narrow.offset[1], 0.5f, 1e-4f, "窄视口淡出宽度按半宽封顶");
    CheckNear(narrow.offset[2], 0.5f, 1e-4f, "半宽封顶时两侧停靠点重合");
    Check(!gw::MarqueeFadeValid(200.0f, 0.0f), "零淡出不是有效羽化");
    Check(!gw::MarqueeFadeValid(20.0f, 10.0f), "淡出占满半宽不是有效羽化");
    Check(gw::MarqueeFadeValid(200.0f, 10.0f), "常规视口接受固定淡出");
    Check(gw::MarqueeFadeValid(20.0f, 6.0f), "窄视口仍保留实心可读区");
    CheckNear(gw::PeekTitleFadeDip(200.0f), 10.0f, 1e-4f, "常规视口淡出封顶十 dip");
    CheckNear(gw::PeekTitleFadeDip(20.0f), 6.0f, 1e-4f, "窄视口按比例收缩淡出");
    CheckNear(gw::PeekTitleFadeDip(0.0f), 0.0f, 1e-4f, "零宽视口不产生淡出");
    CheckNear(gw::PeekTitleFadeDip(-5.0f), 0.0f, 1e-4f, "负宽视口不产生淡出");
    Check(gw::MarqueeStripTracksDock(0.0f), "完整位置条带随窗口移动");
    Check(gw::MarqueeStripTracksDock(0.5f), "收起中段条带继续随窗口移动");
    Check(gw::MarqueeStripTracksDock(0.998f), "接近完全收起仍保持条带");
    Check(!gw::MarqueeStripTracksDock(gw::kDockTitleHiddenProgress), "完全收起阈值停用条带");
    Check(!gw::MarqueeStripTracksDock(1.0f), "完全收起后条带停用");

    // 形变标题交叉淡化：胶囊放不下、速览放得下的标题，
    // 滚动副本随标题带变宽淡出，起点完整标题淡入；两端都能放下或两端都放不下时
    // 不进入收敛态
    const gw::PeekMorphTitleAlphas compact_alpha =
        gw::ComputePeekMorphTitleAlphas(120.0f, 76.0f, 76.0f, 230.0f);
    Check(compact_alpha.settling, "胶囊放不下且速览放得下时进入收敛态");
    CheckNear(compact_alpha.scroll, 1.0f, 1e-4f, "收敛起点保留滚动副本");
    CheckNear(compact_alpha.full, 0.0f, 1e-4f, "收敛起点不显示完整标题");
    const gw::PeekMorphTitleAlphas peek_alpha =
        gw::ComputePeekMorphTitleAlphas(120.0f, 230.0f, 76.0f, 230.0f);
    CheckNear(peek_alpha.scroll, 0.0f, 1e-4f, "收敛终点淡出滚动副本");
    CheckNear(peek_alpha.full, 1.0f, 1e-4f, "收敛终点完成完整标题");
    const gw::PeekMorphTitleAlphas mid_alpha =
        gw::ComputePeekMorphTitleAlphas(120.0f, 110.0f, 76.0f, 230.0f);
    CheckNear(mid_alpha.scroll + mid_alpha.full, 1.0f, 1e-4f,
              "收敛过程两侧不透明度互补");
    Check(gw::ComputePeekMorphTitleAlphas(120.0f, 115.0f, 76.0f, 230.0f).full >
              gw::ComputePeekMorphTitleAlphas(120.0f, 105.0f, 76.0f, 230.0f).full,
          "完整标题不透明度随标题带变宽单调上升");
    const gw::PeekMorphTitleAlphas fit_alpha =
        gw::ComputePeekMorphTitleAlphas(120.0f, 120.0f, 76.0f, 230.0f);
    CheckNear(fit_alpha.scroll, 0.0f, 1e-4f, "标题放下时滚动副本已完全淡出");
    CheckNear(fit_alpha.full, 1.0f, 1e-4f, "标题放下时完整标题已完全就位");
    const gw::PeekMorphTitleAlphas before_fit_alpha =
        gw::ComputePeekMorphTitleAlphas(120.0f, 119.0f, 76.0f, 230.0f);
    Check(before_fit_alpha.full > 0.98f && before_fit_alpha.scroll < 0.02f,
          "放下前一帧完整标题已基本就位，翻转无大幅透明度跳变");
    Check(!gw::ComputePeekMorphTitleAlphas(70.0f, 110.0f, 76.0f, 230.0f).settling,
          "胶囊可完整显示时不进入收敛态");
    Check(!gw::ComputePeekMorphTitleAlphas(250.0f, 110.0f, 76.0f, 230.0f).settling,
          "速览仍溢出时不进入收敛态");

    // 条带接管裁决：仅标题溢出、动效开启、形态稳定且条带就绪四项全满足才接管
    Check(gw::MarqueeStripOwnsTitle(true, true, true, true), "条件齐备时条带接管标题");
    Check(!gw::MarqueeStripOwnsTitle(false, true, true, true), "未溢出不接管");
    Check(!gw::MarqueeStripOwnsTitle(true, false, true, true), "减少动效不接管");
    Check(!gw::MarqueeStripOwnsTitle(true, true, false, true), "过渡期不稳定态不接管");
    Check(!gw::MarqueeStripOwnsTitle(true, true, true, false), "条带未就绪不接管");
    for (int mask = 0; mask < 16; ++mask) {
        const bool owns = gw::MarqueeStripOwnsTitle((mask & 1) != 0, (mask & 2) != 0,
                                                    (mask & 4) != 0, (mask & 8) != 0);
        Check(owns == (mask == 15), "任意条件缺失都不得由条带接管标题");
    }

    // 滚动溢出以静态标题带宽度为唯一基准：静态放不下的标题必须滚动，
    // 静态放得下的标题永不滚动，不存在超出静态带宽却达不到滚动门槛的省略死区
    Check(!gw::MarqueeTitleOverflows(75.0f, 75.0f), "恰好放得下不滚动");
    Check(!gw::MarqueeTitleOverflows(76.0f, 75.0f), "容差内的微溢出仍按放得下处理");
    Check(gw::MarqueeTitleOverflows(77.0f, 75.0f), "超过静态带宽即滚动");
    Check(gw::MarqueeTitleOverflows(82.85f, 75.0f),
          "此前落在省略死区的宽度必须滚动");
    Check(gw::MarqueeTitleOverflows(241.0f, 228.0f), "速览态沿用同一判据");

    // 条带失败退避：首次 2s，逐次翻倍，封顶 60s，避免瞬时故障永久降级或重建风暴
    Check(gw::StripRetryDelayMs(0) == 2000 && gw::StripRetryDelayMs(1) == 2000,
          "退避首次等待两秒");
    Check(gw::StripRetryDelayMs(2) == 4000 && gw::StripRetryDelayMs(3) == 8000,
          "退避按指数增长");
    Check(gw::StripRetryDelayMs(5) == 32000, "退避继续翻倍");
    Check(gw::StripRetryDelayMs(6) == 60000 && gw::StripRetryDelayMs(99) == 60000,
          "退避封顶一分钟");

    // 退避状态机：失败登记等待、到点才允许重建、重建后档位递增、就绪即清零
    gw::StripRetryState state;
    gw::StripRetryDecision decision = gw::StripRetryStep(state, false, false, 1000);
    Check(!decision.rebuild && decision.wait_ms == 0 && state.due_ms == 0,
          "未就绪且未失败不登记退避");
    decision = gw::StripRetryStep(state, false, true, 1000);
    Check(!decision.rebuild && decision.wait_ms == 2000 && state.due_ms == 3000,
          "首次失败登记两秒等待");
    decision = gw::StripRetryStep(state, false, true, 2999);
    Check(!decision.rebuild && decision.wait_ms == 1, "等待期内不重建");
    decision = gw::StripRetryStep(state, false, true, 3000);
    Check(decision.rebuild, "等待到点才允许重建");
    Check(gw::StripRetryConsume(state, 3000) == 4000 && state.attempt == 2 &&
              state.due_ms == 7000,
          "首次重建推进到四秒档");
    decision = gw::StripRetryStep(state, false, true, 6000);
    Check(!decision.rebuild && decision.wait_ms == 1000, "第二档等待期内不重建");
    decision = gw::StripRetryStep(state, false, true, 7000);
    Check(decision.rebuild, "第二档到点允许重建");
    Check(gw::StripRetryConsume(state, 7000) == 8000 && state.attempt == 3,
          "第二次重建推进到八秒档");
    decision = gw::StripRetryStep(state, true, false, 6000);
    Check(!decision.rebuild && decision.wait_ms == 0 && state.attempt == 0 &&
              state.due_ms == 0,
          "就绪立即清零退避");
}

void TestMarqueeDpiPhaseContinuity() {
    constexpr float kSpeed = 26.0f;
    constexpr float kTextWidth = 199.4f;
    constexpr float kGap = 28.0f;
    const float raw_cycle = kTextWidth + kGap;
    const unsigned kDpis[] = {96, 120, 144, 168, 192};
    float quantized[5]{};
    for (int i = 0; i < 5; ++i) {
        quantized[i] = gw::QuantizeMarqueeCycleDip(raw_cycle, kDpis[i]);
        const float pixels = quantized[i] * static_cast<float>(kDpis[i]) / 96.0f;
        CheckNear(pixels, std::round(pixels), 1e-3f, "量化周期落在物理像素网格");
        Check(std::fabs(quantized[i] - raw_cycle) <=
                  96.0f / static_cast<float>(kDpis[i]) * 0.5f + 1e-3f,
              "周期量化误差不超过半像素");
    }
    Check(quantized[0] != quantized[4], "不同 DPI 档位产生不同量化周期");

    // 运行中逐档切换：可见相位只允许整周期折算，绝不归零重置
    gw::MarqueePhaseClock clock;
    gw::MarqueeClockReset(clock, 0.0);
    gw::MarqueeClockRebaseCycle(clock, quantized[0], 0.0, kSpeed);
    gw::MarqueeClockResume(clock, 0.0);
    double now = 0.0;
    for (int i = 1; i < 5; ++i) {
        now += 3.7;
        const float before = gw::MarqueeClockPhaseAt(clock, now, kSpeed);
        gw::MarqueeClockRebaseCycle(clock, quantized[i], now, kSpeed);
        const float after = gw::MarqueeClockPhaseAt(clock, now, kSpeed);
        const bool unchanged = std::fabs(after - before) <= 1e-3f;
        const bool wrapped = before >= quantized[i] - 1e-3f &&
                             std::fabs(before - after - quantized[i]) <= 1e-3f;
        Check(unchanged || wrapped, "DPI 切换只允许整周期折算");
        Check(after > 1e-3f || before <= 1e-3f, "DPI 切换不得把相位归零");
        // 切换后继续推进：一个步长的位移必须等于速度乘时间，速率不跳变
        const double step_time = 0.25;
        const float advanced = gw::MarqueeClockPhaseAt(clock, now + step_time, kSpeed);
        float expected = after + kSpeed * static_cast<float>(step_time);
        if (expected >= quantized[i]) {
            expected -= quantized[i];
        }
        CheckNear(advanced, expected, 1e-2f, "DPI 切换后推进速率不跳变");
        now += step_time;
    }

    // 中段切换：新周期与旧周期仅差亚像素，可见相位必须原样保持
    gw::MarqueePhaseClock mid_clock;
    gw::MarqueeClockReset(mid_clock, 0.0);
    gw::MarqueeClockRebaseCycle(mid_clock, quantized[4], 0.0, kSpeed);
    gw::MarqueeClockResume(mid_clock, 0.0);
    const float mid_before = gw::MarqueeClockPhaseAt(mid_clock, 4.0, kSpeed);
    Check(mid_before > quantized[4] * 0.2f && mid_before < quantized[4] * 0.8f,
          "中段采样点确实位于周期中段");
    gw::MarqueeClockRebaseCycle(mid_clock, quantized[0], 4.0, kSpeed);
    CheckNear(gw::MarqueeClockPhaseAt(mid_clock, 4.0, kSpeed), mid_before, 1e-3f,
              "中段切换可见相位完全保持");

    // 周期边界切换：只允许回绕一个新周期，回绕后位置连续且不为零起点
    gw::MarqueePhaseClock edge_clock;
    gw::MarqueeClockReset(edge_clock, 0.0);
    gw::MarqueeClockRebaseCycle(edge_clock, quantized[4], 0.0, kSpeed);
    gw::MarqueeClockResume(edge_clock, 0.0);
    const double edge_time = (quantized[4] - 0.2) / kSpeed;
    const float edge_before = gw::MarqueeClockPhaseAt(edge_clock, edge_time, kSpeed);
    Check(edge_before >= quantized[0], "边界采样点位于旧周期末端");
    gw::MarqueeClockRebaseCycle(edge_clock, quantized[0], edge_time, kSpeed);
    const float edge_after = gw::MarqueeClockPhaseAt(edge_clock, edge_time, kSpeed);
    CheckNear(edge_before - edge_after, quantized[0], 1e-2f, "边界切换只回绕一个新周期");
    CheckNear(edge_after, edge_before - quantized[0], 1e-2f, "回绕后可见位置连续");

    // 冻结态：冻结值不随后台时间推进，周期切换也不推进，恢复后从冻结值接续
    gw::MarqueeClockFreeze(clock, now, kSpeed);
    const float frozen = gw::MarqueeClockPhaseAt(clock, now, kSpeed);
    CheckNear(gw::MarqueeClockPhaseAt(clock, now + 12.0, kSpeed), frozen, 1e-4f,
              "冻结后相位不随后台时间推进");
    gw::MarqueeClockRebaseCycle(clock, quantized[0], now + 12.0, kSpeed);
    const float frozen_rebased = gw::MarqueeClockPhaseAt(clock, now + 12.0, kSpeed);
    const bool frozen_unchanged = std::fabs(frozen_rebased - frozen) <= 1e-3f;
    const bool frozen_wrapped =
        frozen >= quantized[0] - 1e-3f &&
        std::fabs(frozen - frozen_rebased - quantized[0]) <= 1e-3f;
    Check(frozen_unchanged || frozen_wrapped, "冻结态周期切换不推进相位");
    gw::MarqueeClockResume(clock, now + 12.0);
    CheckNear(gw::MarqueeClockPhaseAt(clock, now + 12.0, kSpeed), frozen_rebased, 1e-4f,
              "恢复瞬间相位与冻结值一致");
    const float resumed = gw::MarqueeClockPhaseAt(clock, now + 12.5, kSpeed);
    float expected_resume = frozen_rebased + kSpeed * 0.5f;
    if (expected_resume >= quantized[0]) {
        expected_resume -= quantized[0];
    }
    CheckNear(resumed, expected_resume, 1e-2f, "恢复后位移不含冻结区间");

    // 同周期重定基不改变相位与锚点：逐帧调用不产生额外漂移
    gw::MarqueePhaseClock stable_clock;
    gw::MarqueeClockReset(stable_clock, 0.0);
    gw::MarqueeClockRebaseCycle(stable_clock, quantized[2], 0.0, kSpeed);
    gw::MarqueeClockResume(stable_clock, 0.0);
    const float stable_before = gw::MarqueeClockPhaseAt(stable_clock, 2.0, kSpeed);
    gw::MarqueeClockRebaseCycle(stable_clock, quantized[2], 2.0, kSpeed);
    CheckNear(gw::MarqueeClockPhaseAt(stable_clock, 2.0, kSpeed), stable_before, 1e-4f,
              "同周期重定基不改变相位");

    // 复位语义：换标题回到起点并停表，等待下一次接续
    gw::MarqueeClockReset(stable_clock, 5.0);
    CheckNear(gw::MarqueeClockPhaseAt(stable_clock, 9.0, kSpeed), 0.0f, 1e-4f,
              "复位后停在起点");
}

void TestIslandInteractions() {
    using Kind = gw::IslandHit::Kind;
    constexpr float pad = gw::metric::kWindowPad;

    gw::IslandHitInput input;
    input.state = gw::IslandState::Compact;
    input.x = pad + 20.0f;
    input.y = pad + 10.0f;
    Check(gw::HitTestIsland(input).kind == Kind::Expand, "胶囊任意位置都是展开入口");
    input.x = 0.0f;
    input.y = 0.0f;
    Check(gw::HitTestIsland(input).kind == Kind::None, "圆角之外不命中");

    const gw::IslandMetrics peek = gw::MetricsFor(gw::IslandState::Peek);
    const gw::RectF peek_play = gw::HoverPlayButton(peek);
    input.state = gw::IslandState::Peek;
    input.media_available = true;
    input.media_can_toggle = true;
    input.x = (peek_play.left + peek_play.right) * 0.5f;
    input.y = (peek_play.top + peek_play.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::PeekPlay, "速览层播放按钮单独命中");
    input.x = pad + 60.0f;
    Check(gw::HitTestIsland(input).kind == Kind::Expand, "速览层其余区域展开");

    const gw::IslandMetrics expanded = gw::MetricsFor(gw::IslandState::Expanded);
    input.state = gw::IslandState::Expanded;
    input.tab = gw::IslandTab::Media;
    input.clipboard_count = 3;
    input.file_count = 3;
    input.screenshot_count = 3;
    input.media_can_previous = false;
    input.media_can_next = false;
    input.media_can_seek = false;
    const gw::IslandLayout media = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Media, expanded.width, expanded.height, 3);
    input.x = (media.tab[1].left + media.tab[1].right) * 0.5f;
    input.y = (media.tab[1].top + media.tab[1].bottom) * 0.5f;
    gw::IslandHit hit = gw::HitTestIsland(input);
    Check(hit.kind == Kind::Tab && hit.index == 1 && hit.actionable(), "分段控件命中页签");
    input.y = media.segmented.top + 1.0f;
    Check(gw::HitTestIsland(input).kind == Kind::Tab,
          "分段控件内边距仍属于页签组，不关闭面板");

    input.x = (media.play.left + media.play.right) * 0.5f;
    input.y = (media.play.top + media.play.bottom) * 0.5f;
    hit = gw::HitTestIsland(input);
    Check(hit.kind == Kind::Play && hit.enabled, "播放按钮可执行");

    input.x = (media.previous.left + media.previous.right) * 0.5f;
    input.y = (media.previous.top + media.previous.bottom) * 0.5f;
    Check(!gw::HitTestIsland(input).actionable(), "不可用的上一首不产生手型与动作");

    input.x = (media.progress_track.left + media.progress_track.right) * 0.5f;
    input.y = (media.progress_track.top + media.progress_track.bottom) * 0.5f;
    Check(!gw::HitTestIsland(input).actionable(), "不可拖动时进度条不响应");

    // 内容表面：封面、标题、歌手、元信息与控件之间的空隙都不关闭面板
    input.x = (media.art.left + media.art.right) * 0.5f;
    input.y = (media.art.top + media.art.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::ContentSurface, "封面属于内容表面");
    input.x = (media.title.left + media.title.right) * 0.5f;
    input.y = (media.title.top + media.title.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::ContentSurface, "标题属于内容表面");
    input.y = (media.artist.top + media.artist.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::ContentSurface, "歌手属于内容表面");
    input.y = (media.meta.top + media.meta.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::ContentSurface, "元信息属于内容表面");
    input.x = (media.play.left + media.play.right) * 0.5f;
    input.y = media.progress_hit.bottom + 2.0f;
    Check(gw::HitTestIsland(input).kind == Kind::ContentSurface, "控件之间的空隙属于内容表面");

    // 页签缝隙归内容表面，页签带两侧才是壳层留白
    const float band_center = media.segmented.top + media.segmented.height() * 0.5f;
    input.x = (media.tab[0].right + media.tab[1].left) * 0.5f;
    input.y = band_center;
    Check(gw::HitTestIsland(input).kind == Kind::ContentSurface, "页签缝隙不关闭面板");
    input.x = media.content.left + 6.0f;
    input.y = band_center;
    Check(gw::HitTestIsland(input).kind == Kind::ShellBlank, "页签带左侧留白是关闭目标");
    input.x = media.content.right - 6.0f;
    Check(gw::HitTestIsland(input).kind == Kind::ShellBlank, "页签带右侧留白是关闭目标");
    Check(gw::ShellBlankContains(media, expanded.radius, 2.0f, 150.0f),
          "内边距环与圆角衬边属于壳层留白");
    Check(!gw::ShellBlankContains(media, expanded.radius, 200.0f, 160.0f),
          "面板内容区不属于壳层留白");

    // 无媒体时整页是内容表面：空态由内容占据，点击不得收起面板
    gw::IslandHitInput empty_media = input;
    empty_media.tab = gw::IslandTab::Media;
    empty_media.media_available = false;
    empty_media.x = (media.list.left + media.list.right) * 0.5f;
    empty_media.y = (media.list.top + media.list.bottom) * 0.5f;
    Check(gw::HitTestIsland(empty_media).kind == Kind::ContentSurface,
          "无媒体空态整页属于内容表面");

    input.tab = gw::IslandTab::Clipboard;
    const gw::IslandLayout clipboard = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Clipboard, expanded.width, expanded.height, 3);
    const gw::RectF row0 = gw::ListRowRect(clipboard, 0, 0.0f);
    input.x = row0.left + 20.0f;
    input.y = (row0.top + row0.bottom) * 0.5f;
    hit = gw::HitTestIsland(input);
    Check(hit.kind == Kind::ClipboardRow && hit.index == 0 && hit.actionable(),
          "剪贴板卡片整体命中且直接复制");

    // 行尾原动作按钮区域同样是复制目标，卡片不再暴露行内按钮
    input.x = row0.right - 20.0f;
    Check(gw::HitTestIsland(input).kind == Kind::ClipboardRow, "卡片尾部同样直接复制");

    const gw::RectF row1 = gw::ListRowRect(clipboard, 1, 0.0f);
    input.y = (row1.top + row1.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).index == 1, "第二行索引正确");

    input.y = row0.bottom + 2.0f;
    input.x = row0.left + 20.0f;
    Check(gw::HitTestIsland(input).kind == Kind::ContentSurface, "行间隙属于内容表面");

    input.y = clipboard.list.top - 12.0f;
    input.x = clipboard.list.left + 20.0f;
    Check(gw::HitTestIsland(input).kind == Kind::ContentSurface,
          "页签带与列表之间的页头带属于内容表面");
    Check(!gw::IsDismissSurface(gw::HitTestIsland(input).kind), "页头带点击不关闭面板");

    input.tab = gw::IslandTab::Screenshots;
    input.scroll = 0.0f;
    const gw::IslandLayout screenshots = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Screenshots, expanded.width,
        expanded.height, 3);
    const gw::RectF shot_row = gw::ListRowRect(screenshots, 0, 0.0f);
    const gw::RectF thumb = gw::ScreenshotThumbRect(shot_row);
    input.x = (thumb.left + thumb.right) * 0.5f;
    input.y = (thumb.top + thumb.bottom) * 0.5f;
    hit = gw::HitTestIsland(input);
    Check(hit.kind == Kind::ScreenshotImage && hit.index == 0 && hit.actionable(),
          "截图缩略图进入图片查看");

    input.x = shot_row.right - 40.0f;
    hit = gw::HitTestIsland(input);
    Check(hit.kind == Kind::ScreenshotRow && hit.index == 0 && hit.actionable(),
          "截图卡片其余位置直接复制");

    input.tab = gw::IslandTab::Files;
    const gw::IslandLayout files = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Files, expanded.width, expanded.height, 8);
    input.file_count = 8;
    input.scroll = 0.0f;
    // 行主序：第一行三格 0..2，第二行第一格是索引 3
    const gw::RectF cell0 = gw::GridCellRect(files, 0, 0.0f);
    input.x = (cell0.left + cell0.right) * 0.5f;
    input.y = (cell0.top + cell0.bottom) * 0.5f;
    hit = gw::HitTestIsland(input);
    Check(hit.kind == Kind::FileCell && hit.index == 0 && hit.actionable(),
          "首格命中并可直接选中");

    const gw::RectF cell3 = gw::GridCellRect(files, 3, 0.0f);
    CheckNear(cell3.top, cell0.top + files.row_height + files.row_gap, 0.01f,
              "索引按行主序换行");
    input.x = (cell3.left + cell3.right) * 0.5f;
    input.y = (cell3.top + cell3.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).index == 3, "第二行首格索引正确");

    // 格内右下角（原行内按钮所在区域）仍是格子本体，防止行内按钮复活造成命中分裂
    input.x = cell0.right - 6.0f;
    input.y = cell0.bottom - 6.0f;
    Check(gw::HitTestIsland(input).kind == Kind::FileCell, "格内任意点均为格子本体");

    // 格子间隙按最近格归属：缝的前半仍命中左格，避免缝隙成为关闭死区
    input.x = cell0.right + 2.0f;
    input.y = (cell0.top + cell0.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).index == 0, "格子间隙归属最近格");

    // 末行空槽：8 个条目时第三行第三格为空位，属于内容表面
    input.x = files.list.left + 302.0f;
    input.y = files.list.top + 195.0f;
    Check(gw::HitTestIsland(input).kind == Kind::ContentSurface, "末行空槽不命中格子");

    // 滚动一格行高后，原第一行的位置命中第二行首格
    input.scroll = files.row_height + files.row_gap;
    input.x = (cell0.left + cell0.right) * 0.5f;
    input.y = (cell0.top + cell0.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).index == 3, "滚动后索引随内容移动");
    input.scroll = 0.0f;

    const gw::IslandLayout empty_files = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Files, expanded.width, expanded.height, 0);
    input.file_count = 0;
    input.x = (empty_files.drop_zone.left + empty_files.drop_zone.right) * 0.5f;
    input.y = (empty_files.drop_zone.top + empty_files.drop_zone.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::DropZone,
          "空暂存区是投放表面，不作为空白关闭");
    input.file_count = 3;

    CheckNear(gw::ContentOutAlpha(0.0f), 1.0f, 0.001f, "形变起点旧内容完整");
    CheckNear(gw::ContentOutAlpha(1.0f), 0.0f, 0.001f, "形变终点旧内容退场");
    CheckNear(gw::ContentInAlpha(0.0f), 0.0f, 0.001f, "形变起点新内容不可见");
    CheckNear(gw::ContentInAlpha(1.0f), 1.0f, 0.001f, "形变终点新内容完整");
    Check(gw::ContentOutAlpha(0.38f) <= 0.001f && gw::ContentInAlpha(0.38f) <= 0.001f,
          "内容交接之间留出空隙，不重叠");

    CheckNear(gw::ListContentHeight(3, 52.0f, 4.0f), 164.0f, 0.01f,
              "列表内容高度只含行间隙");
    CheckNear(gw::MaxScrollOffset(3, 52.0f, 4.0f, 164.0f), 0.0f, 0.01f,
              "内容未超出时不可滚动");
    CheckNear(gw::MaxScrollOffset(3, 52.0f, 4.0f, 100.0f), 64.0f, 0.01f, "溢出高度等于差");
}

void TestIslandClickAway() {
    using Kind = gw::IslandHit::Kind;
    Check(gw::IsDismissSurface(Kind::ShellBlank), "壳层留白属于关闭目标");
    Check(!gw::IsDismissSurface(Kind::ContentSurface), "内容表面不触发关闭");
    Check(!gw::IsDismissSurface(Kind::None), "窗口之外不属于关闭目标");
    Check(!gw::IsDismissSurface(Kind::Play), "播放控件不触发关闭");
    Check(!gw::IsDismissSurface(Kind::ClipboardRow), "列表行不触发关闭");
    Check(!gw::IsDismissSurface(Kind::DropZone), "空投放区不触发关闭");

    Check(gw::IsOutsidePressEligible(true, false, false), "展开且空闲时外部按下计入关闭");
    Check(!gw::IsOutsidePressEligible(false, false, false), "收起态不观察外部按下");
    Check(!gw::IsOutsidePressEligible(true, true, false), "进行中的手势不当作外部点击");
    Check(!gw::IsOutsidePressEligible(true, false, true), "窗口内按下由窗口自身裁决");

    Check(gw::ShouldDismissOnOutsideRelease(true, false, false, false), "外部按下的释放执行关闭");
    Check(!gw::ShouldDismissOnOutsideRelease(false, false, false, false), "收起态释放不关闭");
    Check(!gw::ShouldDismissOnOutsideRelease(true, true, false, false), "手势进行中释放不关闭");
    Check(!gw::ShouldDismissOnOutsideRelease(true, false, true, false), "拖入文件后的释放不关闭");
    Check(!gw::ShouldDismissOnOutsideRelease(true, false, false, true), "拖动后释放不关闭");
}

// 关闭集合属性测试：逐点遍历展开面板，断言「可关闭点」严格等于壳层留白带，
// 且内容区任意点都有明确归属，防止命中外侧再次失控。
void TestIslandDismissSurfaceProperty() {
    const gw::IslandMetrics expanded = gw::MetricsFor(gw::IslandState::Expanded);
    const float width = expanded.width + gw::metric::kWindowPad * 2.0f;
    const float height = expanded.height + gw::metric::kWindowPad * 2.0f;
    const gw::IslandTab tabs[] = {gw::IslandTab::Media, gw::IslandTab::Clipboard,
                                  gw::IslandTab::Screenshots, gw::IslandTab::Files};
    int mismatches = 0;
    int shell_points = 0;
    int content_points = 0;
    for (const gw::IslandTab tab : tabs) {
        for (int available = 0; available <= 1; ++available) {
            gw::IslandHitInput input;
            input.state = gw::IslandState::Expanded;
            input.tab = tab;
            input.clipboard_count = 5;
            input.screenshot_count = 5;
            input.file_count = 5;
            input.media_available = available != 0;
            input.media_can_toggle = available != 0;
            input.media_can_previous = available != 0;
            input.media_can_next = available != 0;
            input.media_can_seek = available != 0;
            const gw::IslandLayout layout = gw::ComputeLayout(
                gw::IslandState::Expanded, tab, expanded.width, expanded.height, 5);
            for (float y = 0.5f; y < height; y += 2.0f) {
                for (float x = 0.5f; x < width; x += 2.0f) {
                    // 圆角内容之外属于内边距环与衬边，由窗口层统一转成壳层留白
                    if (!gw::RoundedRectContains(layout.content, expanded.radius, x, y)) {
                        continue;
                    }
                    input.x = x;
                    input.y = y;
                    const gw::IslandHit hit = gw::HitTestIsland(input);
                    const bool shell =
                        gw::ShellBlankContains(layout, expanded.radius, x, y);
                    if (gw::IsDismissSurface(hit.kind) != shell) {
                        ++mismatches;
                    }
                    if (shell) {
                        ++shell_points;
                    } else {
                        ++content_points;
                        if (hit.kind == gw::IslandHit::Kind::None) {
                            ++mismatches;
                        }
                    }
                }
            }
        }
    }
    Check(mismatches == 0, "面板内可关闭集合严格等于壳层留白带");
    Check(shell_points > 0 && content_points > shell_points * 10,
          "内容表面远大于关闭带，关闭带仅覆盖页签带两侧留白");
}

void TestDockLayout() {
    gw::DockModel empty;
    const gw::DockLayout empty_layout = gw::ComputeDockLayout(empty);
    Check(empty_layout.hint.width() > 0.0f, "空任务栏显示引导文案");
    Check(empty_layout.cells.empty(), "空任务栏没有图标位");

    gw::DockModel model;
    gw::DockApp first;
    first.key = L"a";
    first.name = L"应用一";
    first.pinned = true;
    first.pinned_index = 0;
    gw::DockApp second;
    second.key = L"b";
    second.name = L"应用二";
    second.pinned = true;
    second.pinned_index = 1;
    gw::DockApp running;
    running.key = L"c";
    running.name = L"运行中";
    running.running = true;
    model.apps = {first, second, running};
    model.pinned_count = 2;
    model.running_count = 1;
    const gw::DockLayout layout = gw::ComputeDockLayout(model);
    Check(layout.cells.size() == 3, "任务栏图标数量正确");
    Check(layout.pinned_cells == 2, "固定项数量正确");
    CheckNear(layout.brand.width(), gw::metric::kBrandCell, 0.01f,
              "品牌格宽度符合 G1 任务栏");
    Check(layout.width_dip > layout.cells.back().cell.right + gw::metric::kWindowPad,
          "任务栏宽度包含尾部内边距");
    for (size_t i = 1; i < layout.cells.size(); ++i) {
        Check(layout.cells[i].cell.left > layout.cells[i - 1].cell.left, "图标位从左到右排列");
    }
    Check(gw::PinnedInsertionIndex(layout, layout.cells.front().cell.left - 10.0f) == 0,
          "最左插入位置为 0");
    Check(gw::PinnedInsertionIndex(layout, layout.cells[1].cell.right + 10.0f) == 2,
          "最右插入位置为固定项数量");
    for (int index = 0; index <= layout.pinned_cells; ++index) {
        const float x = gw::PinnedInsertionX(layout, index);
        Check(gw::PinnedInsertionIndex(layout, x) == index, "插入位置与指示线往返一致");
    }
    const float gap_x =
        (layout.cells[0].cell.right + layout.cells[1].cell.left) * 0.5f;
    Check(gw::HitDockCell(layout, gap_x, layout.cells[0].cell.top + 4.0f) == -1,
          "格间隙不可命中图标");
    Check(gw::HitDockCell(layout, layout.cells[0].cell.left + 4.0f,
                          layout.cells[0].cell.top + 4.0f) == 0,
          "图标命中测试");
    Check(gw::HitDockBrand(layout, layout.brand.left + 4.0f, layout.brand.top + 4.0f),
          "品牌入口命中测试");
}

void TestDockLayoutOverflow() {
    gw::DockModel model;
    for (int i = 0; i < 40; ++i) {
        gw::DockApp app;
        app.key = L"app-" + std::to_wstring(i);
        app.name = L"应用";
        app.pinned = true;
        app.pinned_index = i;
        model.apps.push_back(app);
    }
    model.pinned_count = 40;
    const float max_width = 900.0f;
    const gw::DockLayout layout = gw::ComputeDockLayout(model, max_width);
    Check(layout.width_dip <= max_width + 0.5f, "受限宽度不超出可用上限");
    Check(layout.cells.size() == 40, "压缩后仍保留全部图标位");
    Check(layout.cells.back().cell.right <= max_width - gw::metric::kWindowPad + 0.5f,
          "末尾图标位于窗口内");
    for (size_t i = 1; i < layout.cells.size(); ++i) {
        Check(layout.cells[i].cell.left > layout.cells[i - 1].cell.left,
              "压缩后图标位仍严格递增");
        Check(layout.cells[i].cell.width() >= 20.0f, "压缩后格位不小于可点击下限");
        Check(layout.cells[i].icon.width() <= layout.cells[i].cell.width() + 0.01f,
              "图标不超出格位");
        Check(layout.cells[i].icon.width() >= 17.99f, "压缩后图标仍保持可读尺寸");
    }
    const gw::DockLayout natural = gw::ComputeDockLayout(model);
    Check(natural.width_dip > max_width, "不限制宽度时按自然宽度展开");
    Check(natural.cells[0].cell.width() == gw::metric::kAppCell, "自然布局保持原格位尺寸");

    // 超过最小格位可容纳的项数：改为横向滚动，而不是继续压窄导致超宽被裁切
    gw::DockModel many;
    for (int i = 0; i < 80; ++i) {
        gw::DockApp app;
        app.key = L"many-" + std::to_wstring(i);
        app.name = L"应用";
        app.pinned = true;
        app.pinned_index = i;
        many.apps.push_back(app);
    }
    many.pinned_count = 80;
    const gw::DockLayout overflow = gw::ComputeDockLayout(many, max_width);
    Check(overflow.width_dip <= max_width + 0.5f, "极多项数仍不超过可用宽度");
    Check(overflow.scroll_max > 0.0f, "极多项数启用横向滚动");
    Check(overflow.viewport.width() > 0.0f, "溢出时给出图标列可视区");
    Check(overflow.cells.front().cell.width() >= 20.0f, "溢出时格位保持可点击下限");
    Check(overflow.cells.back().cell.right > overflow.viewport.right,
          "初始滚动位置看不到末尾图标");
    Check(gw::HitDockCell(overflow, overflow.viewport.right + 8.0f,
                          (overflow.cells.front().cell.top +
                           overflow.cells.front().cell.bottom) * 0.5f) == -1,
          "可视区之外不可命中");
    const gw::DockLayout scrolled =
        gw::ComputeDockLayout(many, max_width, overflow.scroll_max);
    Check(scrolled.cells.back().cell.right <= scrolled.viewport.right + 0.5f,
          "滚到末尾可完整看到最后一项");
    Check(gw::HitDockCell(scrolled, scrolled.viewport.right - 4.0f,
                          (scrolled.cells.back().cell.top +
                           scrolled.cells.back().cell.bottom) * 0.5f) >= 0,
          "滚动后末尾图标可命中");
}

void TestDockModel(const std::filesystem::path& root) {
    gw::PinnedStore pinned;
    gw::PinnedItem calculator{L"aumid:calc", L"计算器", L"", L"Microsoft.WindowsCalculator"};
    gw::PinnedItem editor{L"path:c:\\tools\\editor.exe", L"编辑器", L"C:\\Tools\\Editor.exe",
                          L""};
    pinned.SetItemsForTest({calculator, editor});

    gw::CatalogSnapshot snapshot;
    gw::RunningApp calculator_running;
    calculator_running.key = calculator.key;
    calculator_running.name = L"计算器";
    calculator_running.aumid = calculator.aumid;
    gw::RunningWindow calculator_window;
    calculator_window.hwnd = reinterpret_cast<HWND>(static_cast<INT_PTR>(0x1));
    calculator_window.title = L"计算器";
    calculator_running.windows.push_back(calculator_window);

    // 键大小写不同也必须与固定项配对
    gw::RunningApp editor_running;
    editor_running.key = L"PATH:C:\\Tools\\Editor.exe";
    editor_running.name = L"编辑器";
    editor_running.exe_path = L"C:\\Tools\\Editor.exe";

    gw::RunningApp packaged;
    packaged.key = L"aumid:mail";
    packaged.name = L"邮件";
    packaged.aumid = L"Microsoft.WindowsMail";
    packaged.exe_path = L"C:\\Program Files\\WindowsApps\\mail.exe";

    snapshot.apps = {calculator_running, editor_running, packaged};

    gw::IconCache icons;
    const gw::DockModel model = gw::BuildDockModel(pinned, &snapshot, icons, 96);
    Check(model.apps.size() == 3, "固定项与运行项合并数量正确");
    Check(model.pinned_count == 2 && model.running_count == 1, "合并计数正确");
    Check(model.apps[0].key == calculator.key && model.apps[0].pinned, "固定项保持用户顺序");
    Check(model.apps[0].pinned_index == 0, "固定项索引递增");
    Check(model.apps[0].running && model.apps[0].windows.size() == 1,
          "固定项与运行中应用合并");
    Check(model.apps[1].key == editor.key && model.apps[1].running,
          "键大小写不同仍视为同一应用");
    Check(model.apps[1].pinned_index == 1, "第二固定项索引正确");
    Check(model.apps[2].key == packaged.key && !model.apps[2].pinned,
          "未固定运行项追加在固定项之后");
    Check(model.apps[2].target.empty() && model.apps[2].aumid == packaged.aumid,
          "打包应用以 AUMID 启动而不是宿主 exe");
    Check(gw::BuildDockModel(pinned, nullptr, icons, 96).running_count == 0,
          "无窗口目录时只有固定项");

    // 快捷方式以路径身份固定、运行项以 AUMID 身份出现：必须合并为同一格
    gw::PinnedStore identity_pinned;
    gw::PinnedItem shortcut_item{L"path:d:\\software\\chat\\chat.exe", L"聊天",
                                 L"C:\\Users\\Public\\Desktop\\聊天.lnk", L"",
                                 L"D:\\Software\\Chat\\Chat.exe"};
    identity_pinned.SetItemsForTest({shortcut_item});
    gw::CatalogSnapshot identity_snapshot;
    gw::RunningApp chat_running;
    chat_running.key = L"aumid:chat.app";
    chat_running.name = L"聊天";
    chat_running.aumid = L"Chat.App";
    chat_running.exe_path = L"D:\\Software\\Chat\\Chat.exe";
    identity_snapshot.apps = {chat_running};
    const gw::DockModel identity_model =
        gw::BuildDockModel(identity_pinned, &identity_snapshot, icons, 96);
    Check(identity_model.apps.size() == 1, "跨身份形式不产生重复格子");
    Check(identity_model.apps[0].pinned && identity_model.apps[0].running,
          "跨身份形式合并为固定且运行");
    Check(identity_model.apps[0].exe == chat_running.exe_path, "合并后携带可执行文件身份");

    // 不同打包应用共享宿主 exe：有 AUMID 时不得按 exe 互相合并
    gw::PinnedStore hosted_pinned;
    gw::PinnedItem hosted_item{L"aumid:mail.app", L"邮件", L"", L"Mail.App",
                               L"C:\\Windows\\System32\\ApplicationFrameHost.exe"};
    hosted_pinned.SetItemsForTest({hosted_item});
    gw::CatalogSnapshot hosted_snapshot;
    gw::RunningApp hosted_running;
    hosted_running.key = L"aumid:game.app";
    hosted_running.name = L"游戏";
    hosted_running.aumid = L"Game.App";
    hosted_running.exe_path = L"C:\\Windows\\System32\\ApplicationFrameHost.exe";
    hosted_snapshot.apps = {hosted_running};
    const gw::DockModel hosted_model =
        gw::BuildDockModel(hosted_pinned, &hosted_snapshot, icons, 96);
    Check(hosted_model.apps.size() == 2, "不同打包应用不按宿主进程合并");

    Check(gw::FindRunningApp(identity_snapshot, L"", L"D:\\Software\\Chat\\Chat.exe") != nullptr,
          "按可执行文件身份查找运行项");
    Check(gw::FindRunningApp(identity_snapshot, L"", L"") == nullptr, "空身份不命中任何运行项");
    Check(gw::DockIconSource(model.apps[2]) == packaged.exe_path,
          "打包运行项的图标来源退回可执行文件路径");
    Check(gw::DockIconSource(identity_model.apps[0]) == shortcut_item.target,
          "合并固定项的图标来源优先使用目标路径");

    // 图标服务恢复后的缓存回读：运行中应用与合并固定项都必须命中同一缓存键
    const std::wstring icon_file = (root / L"fallback-icon-source.txt").wstring();
    Check(gw::store::WriteLines(icon_file, {L"icon"}), "回退图标源文件创建成功");
    gw::IconCache cached_icons;
    const std::wstring running_key = gw::IconKey(icon_file, L"", 96);
    // 缓存键必须包含尺寸：DPI 变化后的不同像素尺寸请求不得共用同一张位图
    Check(running_key != gw::IconKey(icon_file, L"", 48),
          "图标缓存键必须包含尺寸");
    Check(running_key == gw::IconKey(icon_file, L"", 96),
          "同源同尺寸图标键保持稳定");
    Check(cached_icons.Ensure(running_key, icon_file, L"", 96, 0) != nullptr,
          "运行中应用测试图标写入缓存");
    gw::CatalogSnapshot fallback_snapshot;
    gw::RunningApp fallback_running;
    fallback_running.key = L"path:fallback";
    fallback_running.name = L"回退应用";
    fallback_running.exe_path = icon_file;
    fallback_snapshot.apps = {fallback_running};
    const gw::DockModel fallback_model =
        gw::BuildDockModel(gw::PinnedStore{}, &fallback_snapshot, cached_icons, 96);
    Check(fallback_model.apps.size() == 1 && fallback_model.apps[0].icon != nullptr,
          "运行中应用图标可从缓存回读");
    Check(gw::DockIconSource(fallback_model.apps[0]) == icon_file,
          "运行中应用图标来源使用可执行文件路径");

    gw::PinnedStore merged_pinned;
    gw::PinnedItem merged_item{L"aumid:merged.app", L"合并应用", L"", L"Merged.App"};
    merged_pinned.SetItemsForTest({merged_item});
    gw::CatalogSnapshot merged_snapshot;
    gw::RunningApp merged_running;
    merged_running.key = L"aumid:merged.app";
    merged_running.name = L"合并应用";
    merged_running.aumid = L"Merged.App";
    merged_running.exe_path = icon_file;
    merged_snapshot.apps = {merged_running};
    const std::wstring merged_key = gw::IconKey(icon_file, L"Merged.App", 96);
    Check(cached_icons.Ensure(merged_key, icon_file, L"Merged.App", 96, 0) != nullptr,
          "合并固定项测试图标写入缓存");
    const gw::DockModel merged_model =
        gw::BuildDockModel(merged_pinned, &merged_snapshot, cached_icons, 96);
    Check(merged_model.apps.size() == 1 && merged_model.apps[0].pinned &&
              merged_model.apps[0].running,
          "固定项与运行项按 AUMID 合并");
    Check(merged_model.apps[0].icon != nullptr, "合并固定项图标可从缓存回读");
}

void TestDockIndicator() {
    gw::DockIndicator indicator;
    std::vector<gw::DockIndicator::Target> targets(2);
    Check(!indicator.Step(targets, 1.0f / 60.0f, true), "无运行应用时指示线静止");
    CheckNear(indicator.At(0).presence, 0.0f, 0.001f, "未运行应用没有指示线");

    // 冷启动：运行指示必须逐帧淡入，不得在首帧直接完整出现
    targets[0].running = true;
    targets[0].active = true;
    Check(indicator.Step(targets, 1.0f / 60.0f, true), "冷启动指示线进入过渡");
    Check(indicator.At(0).presence > 0.0f && indicator.At(0).presence < 0.5f,
          "冷启动首帧只出现部分指示线");
    Check(indicator.At(0).level < 0.5f, "冷启动首帧未直接生长到完整横线");
    for (int frame = 0; frame < 120; ++frame) {
        indicator.Step(targets, 1.0f / 60.0f, true);
    }
    CheckNear(indicator.At(0).presence, 1.0f, 0.002f, "淡入完成后指示线完全存在");
    CheckNear(indicator.At(0).level, 1.0f, 0.002f, "前台激活后生长为完整横线");

    // 关闭最后一个窗口：存在度逐帧衰减，不得瞬间消失
    targets[0].running = false;
    targets[0].active = false;
    Check(indicator.Step(targets, 1.0f / 60.0f, true), "关闭窗口后指示线进入退场");
    Check(indicator.At(0).presence < 1.0f && indicator.At(0).presence > 0.5f,
          "关闭首帧指示线仍在淡出而非消失");
    for (int frame = 0; frame < 120; ++frame) {
        indicator.Step(targets, 1.0f / 60.0f, true);
    }
    CheckNear(indicator.At(0).presence, 0.0f, 0.002f, "退场结束指示线完全消失");
    CheckNear(indicator.At(0).level, 0.0f, 0.002f, "消失后生长程度归零");

    // 后台运行：只有短横线，不生长
    targets[1].running = true;
    for (int frame = 0; frame < 120; ++frame) {
        indicator.Step(targets, 1.0f / 60.0f, true);
    }
    CheckNear(indicator.At(1).presence, 1.0f, 0.002f, "后台运行应用显示运行指示");
    CheckNear(indicator.At(1).level, 0.0f, 0.002f, "后台运行保持短横线");

    // 悬停驱动生长，离开后平滑收缩
    targets[1].hover = 1.0f;
    indicator.Step(targets, 1.0f / 60.0f, true);
    Check(indicator.At(1).level > 0.0f && indicator.At(1).level < 1.0f,
          "悬停首帧开始生长");
    for (int frame = 0; frame < 120; ++frame) {
        indicator.Step(targets, 1.0f / 60.0f, true);
    }
    CheckNear(indicator.At(1).level, 1.0f, 0.002f, "悬停生长到完整横线");
    targets[1].hover = 0.0f;
    for (int frame = 0; frame < 120; ++frame) {
        indicator.Step(targets, 1.0f / 60.0f, true);
    }
    CheckNear(indicator.At(1).level, 0.0f, 0.002f, "离开悬停后收缩回短横线");

    // 重排：视觉状态跟随稳定键迁移，不跳到相邻图标
    gw::DockIndicator reordered;
    std::vector<gw::DockIndicator::Target> pair(2);
    pair[0].running = true;
    pair[0].active = true;
    pair[1].running = true;
    for (int frame = 0; frame < 120; ++frame) {
        reordered.Step(pair, 1.0f / 60.0f, true);
    }
    reordered.Remap({L"a", L"b"}, {L"b", L"a"});
    CheckNear(reordered.At(0).level, 0.0f, 0.002f, "重排后短横线不跳到完整横线");
    CheckNear(reordered.At(1).level, 1.0f, 0.002f, "重排后完整横线跟随原应用");

    // 禁用动画：立即收敛且不占用帧循环
    gw::DockIndicator instant;
    std::vector<gw::DockIndicator::Target> single(1);
    single[0].running = true;
    single[0].active = true;
    Check(!instant.Step(single, 1.0f / 60.0f, false), "禁用动画时指示线立即静止");
    CheckNear(instant.At(0).presence, 1.0f, 0.001f, "禁用动画时指示线直接存在");
    CheckNear(instant.At(0).level, 1.0f, 0.001f, "禁用动画时直接使用完整横线");
}

void TestEntranceTimeline() {
    gw::EntranceTimeline timeline;
    const double start = 100.0;
    timeline.Start(gw::EntranceDirection::Enter, start, true);
    gw::EntrancePhases phases = timeline.Sample(start);
    CheckNear(phases.shell, 0.0f, 0.001f, "入场起点壳体尚未滑入");
    CheckNear(phases.content, 0.0f, 0.001f, "入场起点内容不可见");
    Check(!phases.finished, "入场起点未完成");
    phases = timeline.Sample(start + 0.05);
    Check(phases.shell > 0.0f, "入场壳体先于内容推进");
    CheckNear(phases.content, 0.0f, 0.001f, "入场内容按延迟启动");
    const gw::EntrancePhases item_phases = timeline.Sample(start + 0.12);
    Check(timeline.ItemProgress(0, item_phases) > timeline.ItemProgress(5, item_phases),
          "入场图标按格错峰");
    phases = timeline.Sample(start + 10.0);
    CheckNear(phases.shell, 1.0f, 0.001f, "入场终点壳体落位");
    CheckNear(phases.content, 1.0f, 0.001f, "入场终点内容完整");
    Check(phases.finished, "入场终点标记完成");

    timeline.Start(gw::EntranceDirection::Exit, start, true);
    phases = timeline.Sample(start + 0.05);
    Check(phases.content < 1.0f, "退场内容先行淡出");
    CheckNear(phases.shell, 1.0f, 0.001f, "退场壳体按延迟保持落位");
    phases = timeline.Sample(start + 0.12);
    CheckNear(phases.content, 0.0f, 0.001f, "退场内容按独立时长先行隐去");
    Check(!phases.finished, "退场壳体仍在收回");
    phases = timeline.Sample(start + 0.15);
    Check(phases.content < 0.5f, "退场中段内容已大部分隐去");
    phases = timeline.Sample(start + 10.0);
    CheckNear(phases.shell, 0.0f, 0.001f, "退场终点壳体收回");
    CheckNear(phases.content, 0.0f, 0.001f, "退场终点内容不可见");
    Check(phases.finished, "退场终点标记完成");

    // 反向：入场被打断时从当前值接续，不退回到端点
    timeline.Start(gw::EntranceDirection::Enter, start, true);
    phases = timeline.Sample(start + 0.10);
    const float shell_before = phases.shell;
    const float content_before = phases.content;
    timeline.Reverse(start + 0.10, 6);
    const gw::EntrancePhases reversed = timeline.Sample(start + 0.10);
    CheckNear(reversed.shell, shell_before, 0.001f, "反向退场壳体从当前进度接续");
    CheckNear(reversed.content, content_before, 0.001f, "反向退场内容从当前亮度接续");
    Check(timeline.ItemProgress(0, reversed) <= content_before + 0.001f,
          "反向退场图标亮度不超过当前内容");
    Check(timeline.Sample(start + 0.70).finished, "反向退场在剩余行程内完成");

    // 禁用动画：立即终态，不占用帧循环
    gw::EntranceTimeline instant;
    instant.Start(gw::EntranceDirection::Enter, start, false);
    phases = instant.Sample(start);
    Check(phases.finished && phases.shell == 1.0f && phases.content == 1.0f,
          "禁用动画时入场直接完整");
    Check(!instant.active(), "禁用动画时时间线不处于活动态");

    // 压缩时长：关机退场在缩短时长内完成
    gw::EntranceTimeline compressed;
    compressed.Start(gw::EntranceDirection::Exit, start, true, 0.5f);
    phases = compressed.Sample(start + 0.30);
    Check(phases.finished, "压缩退场在缩短时长内完成");
    CheckNear(phases.shell, 0.0f, 0.001f, "压缩退场壳体完全收回");
}

void TestCatalogEvents() {
    using gw::CatalogEventAction;
    using gw::ClassifyCatalogEvent;
    const HWND window = reinterpret_cast<HWND>(static_cast<INT_PTR>(0x1));
    for (const DWORD event : {EVENT_OBJECT_CREATE, EVENT_OBJECT_DESTROY, EVENT_OBJECT_SHOW,
                              EVENT_OBJECT_HIDE, EVENT_OBJECT_CLOAKED,
                              EVENT_OBJECT_UNCLOAKED}) {
        Check(ClassifyCatalogEvent(event, OBJID_WINDOW, 0, window) ==
                  CatalogEventAction::RefreshNow,
              "窗口生命周期事件立即刷新目录");
    }
    Check(ClassifyCatalogEvent(EVENT_OBJECT_NAMECHANGE, OBJID_WINDOW, 0, window) ==
              CatalogEventAction::RefreshSettled,
          "窗口标题变化只做去抖复核");
    Check(ClassifyCatalogEvent(EVENT_OBJECT_CREATE, OBJID_CLIENT, 0, window) ==
              CatalogEventAction::Ignore,
          "非顶层对象事件忽略");
    Check(ClassifyCatalogEvent(EVENT_OBJECT_CREATE, OBJID_WINDOW, 1, window) ==
              CatalogEventAction::Ignore,
          "子元素事件忽略");
    Check(ClassifyCatalogEvent(EVENT_OBJECT_CREATE, OBJID_WINDOW, 0, nullptr) ==
              CatalogEventAction::Ignore,
          "空窗口事件忽略");
    Check(ClassifyCatalogEvent(EVENT_OBJECT_LOCATIONCHANGE, OBJID_WINDOW, 0, window) ==
              CatalogEventAction::Ignore,
          "位置变化等无关事件忽略");
    Check(ClassifyCatalogEvent(EVENT_OBJECT_VALUECHANGE, OBJID_WINDOW, 0, window) ==
              CatalogEventAction::Ignore,
          "值变化等无关事件忽略");
}

void TestLogoMotion() {
    gw::LogoMotion motion;
    CheckNear(motion.energy(), 0.0f, 0.001f, "徽记初始为静止收拢态");
    for (int frame = 0; frame < 90; ++frame) {
        motion.Step(static_cast<double>(frame) / 60.0, true, false, false);
    }
    Check(motion.energy() > 0.3f, "悬停时徽记进入展翅形态");
    motion.Reset();
    CheckNear(motion.energy(), 0.0f, 0.001f, "徽记可复位到静止态");
    motion.Pulse(0.0, gw::kLogoClickPulse);
    float peak = 0.0f;
    for (int frame = 0; frame < 90; ++frame) {
        motion.Step(static_cast<double>(frame) / 60.0, false, false, false);
        peak = std::max(peak, motion.energy());
    }
    Check(peak > 0.2f, "点击脉冲必须产生可见振翅");
}

void TestGeometryAndMotion() {
    const gw::RectF rect{0.0f, 0.0f, 100.0f, 40.0f};
    Check(gw::RoundedRectContains(rect, 12.0f, 50.0f, 20.0f), "圆角矩形中心命中");
    Check(!gw::RoundedRectContains(rect, 12.0f, 1.0f, 1.0f), "圆角矩形角落不命中");
    CheckNear(gw::DipToPx(12.0f, 144), 18.0f, 0.01f, "DPI 换算");
    Check(gw::ClampAxis(10, 20, 5) == 20, "倒置区间按下界收敛");

    // 像素到 DIP 的唯一换算：拖拽收尾与命中在 DPI 变化后使用同一入口
    for (const unsigned dpi : {96u, 120u, 144u, 168u, 192u}) {
        const POINT dip = gw::DipPointFromPixels(POINT{192, 288}, dpi);
        CheckNear(static_cast<float>(dip.x), 192.0f * 96.0f / static_cast<float>(dpi),
                  0.51f, "像素换 DIP 横向按当前 DPI 折算");
        CheckNear(static_cast<float>(dip.y), 288.0f * 96.0f / static_cast<float>(dpi),
                  0.51f, "像素换 DIP 纵向按当前 DPI 折算");
    }
    const POINT zero_dpi = gw::DipPointFromPixels(POINT{96, 48}, 0);
    Check(zero_dpi.x == 96 && zero_dpi.y == 48, "零 DPI 按 96 归一");
    const POINT negative = gw::DipPointFromPixels(POINT{-96, -48}, 192);
    Check(negative.x == -48 && negative.y == -24, "负坐标同样按比例缩放");

    CheckNear(gw::motion::ClampUnit(1.5f), 1.0f, 0.001f, "单位进度上限");
    CheckNear(gw::motion::EaseOutCubic(0.0f), 0.0f, 0.001f, "缓动起点");
    CheckNear(gw::motion::EaseOutCubic(1.0f), 1.0f, 0.001f, "缓动终点");
    Check(gw::motion::EaseOutCubic(0.5f) > 0.5f, "缓出前段速度快");
    CheckNear(gw::motion::SmoothStepUnit(0.0f), 0.0f, 0.001f, "平滑缓动起点");
    CheckNear(gw::motion::SmoothStepUnit(0.5f), 0.5f, 0.001f, "平滑缓动中点");
    CheckNear(gw::motion::SmoothStepUnit(1.0f), 1.0f, 0.001f, "平滑缓动终点");
    CheckNear(gw::motion::SmoothStepUnit(0.25f) + gw::motion::SmoothStepUnit(0.75f),
              1.0f, 0.01f, "平滑缓动对称");
    Check(gw::motion::SmoothStepUnit(0.25f) > 0.125f, "平滑缓动起步不迟滞");
    CheckNear(gw::motion::ElapsedUnit(2.0f, 1.0f), 1.0f, 0.001f, "线性进度钳制");
    float value = 0.0f;
    for (int i = 0; i < 60; ++i) {
        gw::motion::SettleTo(value, 1.0f, 1.0f / 60.0f);
    }
    CheckNear(value, 1.0f, 0.01f, "指数逼近收敛");
}

float Luminance(const D2D1_COLOR_F& color) {
    return gw::contrast::RelativeLuminance(color);
}

void TestContrastMath() {
    using namespace gw::contrast;
    CheckNear(ContrastRatio(1.0f, 0.0f), 21.0f, 0.01f, "黑与白对比度为 21:1");
    CheckNear(ContrastRatio(RelativeLuminance(D2D1_COLOR_F{0.4627f, 0.4627f, 0.4627f, 1.0f}),
                            1.0f),
              4.54f, 0.05f, "中灰对白对比度符合已知值");
    for (float value = 0.0f; value <= 1.0f; value += 0.05f) {
        CheckNear(LinearToSrgb(SrgbToLinear(value)), value, 0.0005f, "线性化往返一致");
    }
    for (float background = 0.0f; background <= 1.0f; background += 0.05f) {
        for (const bool light_ink : {true, false}) {
            const float required = RequiredInkLuminance(background, 4.5f, light_ink);
            const D2D1_COLOR_F nominal = light_ink
                                             ? D2D1_COLOR_F{0.55f, 0.55f, 0.55f, 1.0f}
                                             : D2D1_COLOR_F{0.55f, 0.55f, 0.55f, 1.0f};
            const D2D1_COLOR_F lifted = LiftTowardLuminance(nominal, required, light_ink);
            const float ratio = ContrastRatio(RelativeLuminance(lifted), background);
            // 只有黑白极限本身都无法达标时才允许低于目标；治理器不得在可行区间失效。
            const bool feasible = light_ink ? ContrastRatio(1.0f, background) >= 4.5f
                                            : ContrastRatio(0.0f, background) >= 4.5f;
            if (feasible) {
                Check(ratio >= 4.49f, "抬墨后必须达到目标对比度");
            }
        }
    }
}

void TestThemeBaseline() {
    for (const gw::Tone tone : {gw::Tone::Dark, gw::Tone::Light}) {
        const gw::ThemeTokens dock =
            gw::ResolveTheme(gw::ThemeKind::Glass, tone, gw::SurfaceRole::Dock);
        Check(dock.surface.glass.a > 0.0f && dock.surface.glass.a < 0.01f,
              "光感任务栏保持近乎全透");
        Check(dock.surface.glass.r == dock.surface.glass.g &&
                  dock.surface.glass.g == dock.surface.glass.b,
              "光感玻璃必须无色中性");
        Check(dock.surface.border.a > 0.1f, "光感边缘必须可见");
        Check(Luminance(dock.ink.primary) > 0.8f, "光感文字保持冷白层级");
        Check(dock.interaction.hover.a < dock.interaction.selected.a &&
                  dock.interaction.selected.a < dock.interaction.pressed.a,
              "悬停、选中与按压反馈逐级增强");

        const gw::ThemeTokens island =
            gw::ResolveTheme(gw::ThemeKind::Glass, tone, gw::SurfaceRole::IslandCapsule);
        Check(island.island.surface.a > 0.2f && island.island.surface.a < 0.5f,
              "光感灵动岛表面必须可辨识");
        Check(island.island.surface.r == island.island.surface.g &&
                  island.island.surface.g == island.island.surface.b,
              "光感灵动岛表面必须中性");

        const gw::ThemeTokens menu =
            gw::ResolveTheme(gw::ThemeKind::Glass, tone, gw::SurfaceRole::Menu);
        Check(menu.surface.glass.a >= 0.45f, "光感浮层必须比主界面更实");
        const gw::Palette menu_palette = gw::MakeWindowPalette(menu);
        Check(menu_palette.glass_overlay.a == menu.surface.glass.a,
              "绘制视图必须忠实映射令牌");
    }
}

void TestFrostMaterial() {
    for (const gw::Tone tone : {gw::Tone::Dark, gw::Tone::Light}) {
        for (const gw::SurfaceRole role :
             {gw::SurfaceRole::Dock, gw::SurfaceRole::IslandCapsule,
              gw::SurfaceRole::Menu, gw::SurfaceRole::Tooltip,
              gw::SurfaceRole::Preview}) {
            const gw::ThemeTokens tokens =
                gw::ResolveTheme(gw::ThemeKind::Frost, tone, role);
            Check(tokens.surface.blur, "磨砂主题必须启用背板模糊");
            Check(tokens.surface.grain_alpha > 0.0f, "磨砂主题必须有静态颗粒");
            const float fill = gw::contrast::RelativeLuminance(tokens.surface.glass);
            const float worst = tone == gw::Tone::Dark
                                    ? gw::contrast::EffectiveLuminance(
                                          1.0f, fill, tokens.surface.glass.a)
                                    : gw::contrast::EffectiveLuminance(
                                          0.0f, fill, tokens.surface.glass.a);
            Check(gw::contrast::ContrastRatio(Luminance(tokens.ink.primary), worst) >= 4.5f,
                  "磨砂主文字必须在最坏背景下达标");
            Check(gw::contrast::ContrastRatio(Luminance(tokens.ink.secondary), worst) >=
                      3.5f,
                  "磨砂副文字必须在最坏背景下达标");
            Check(gw::contrast::ContrastRatio(Luminance(tokens.ink.tertiary), worst) >=
                      3.0f,
                  "磨砂三级文字必须在最坏背景下达标");
            Check(gw::contrast::ContrastRatio(Luminance(tokens.ink.danger), worst) >= 3.0f,
                  "磨砂危险色必须在最坏背景下达标");
            Check(gw::contrast::ContrastRatio(Luminance(tokens.ink.success), worst) >= 3.0f,
                  "磨砂成功色必须在最坏背景下达标");
        }
    }
}

void TestMatteFallback() {
    const gw::ThemeTokens frost =
        gw::ResolveTheme(gw::ThemeKind::Frost, gw::Tone::Dark, gw::SurfaceRole::Dock);
    const gw::ThemeTokens matte = gw::MatteFallback(frost);
    Check(!matte.surface.blur, "哑光回退必须关闭模糊开关");
    CheckNear(matte.surface.glass.a, frost.surface.glass.a + 0.04f, 0.001f,
              "哑光回退必须提高材质密度");
    CheckNear(matte.surface.grain_alpha, frost.surface.grain_alpha + 0.008f, 0.001f,
              "哑光回退必须略增颗粒");
}

void TestHighContrastTokens() {
    const gw::ThemeTokens base = gw::ResolveTheme(
        gw::ThemeKind::Glass, gw::Tone::Dark, gw::SurfaceRole::Menu);
    gw::HighContrastColors off;
    Check(gw::SameTokens(gw::HighContrastTokens(base, off), base),
          "高对比关闭时令牌必须原样返回");

    const auto rgba = [](float r, float g, float b) {
        return D2D1_COLOR_F{r, g, b, 1.0f};
    };
    gw::HighContrastColors dark;
    dark.enabled = true;
    dark.window = rgba(0.0f, 0.0f, 0.0f);
    dark.window_text = rgba(1.0f, 1.0f, 1.0f);
    dark.gray_text = rgba(0.2f, 0.2f, 0.2f);
    const gw::ThemeTokens dark_tokens = gw::HighContrastTokens(base, dark);
    Check(dark_tokens.tone == gw::Tone::Dark, "深底高对比令牌为深色调");
    CheckNear(dark_tokens.surface.glass.a, 1.0f, 1e-4f, "高对比材质必须完全不透明");
    CheckNear(dark_tokens.surface.glass.r, 0.0f, 1e-4f, "材质退化为系统背景色");
    Check(!dark_tokens.surface.blur, "高对比关闭背板模糊");
    CheckNear(dark_tokens.surface.grain_alpha, 0.0f, 1e-4f, "高对比关闭颗粒");
    CheckNear(dark_tokens.surface.rim_glow.a, 0.0f, 1e-4f, "高对比关闭内沿柔光");
    CheckNear(dark_tokens.surface.reflection_alpha, 0.0f, 1e-4f, "高对比关闭倒影");
    CheckNear(dark_tokens.ink.primary.g, 1.0f, 1e-4f, "主墨使用系统前景色");
    CheckNear(dark_tokens.ink.tertiary.g, 1.0f, 1e-4f,
              "系统灰字对比不足时三级墨退回主墨");
    const float primary_ratio = gw::contrast::ContrastRatio(
        gw::contrast::RelativeLuminance(dark_tokens.ink.primary),
        gw::contrast::RelativeLuminance(dark_tokens.surface.glass));
    Check(primary_ratio >= 7.0f, "高对比主文字对比度不低于 7:1");
    Check(dark_tokens.interaction.hover.a < dark_tokens.interaction.selected.a &&
              dark_tokens.interaction.selected.a < dark_tokens.interaction.pressed.a,
          "高对比状态遮盖层级保持悬停小于选中小于按压");
    CheckNear(dark_tokens.interaction.indicator.a, 1.0f, 1e-4f, "运行指示必须完全不透明");
    CheckNear(dark_tokens.interaction.chip.lead.a, 0.0f, 1e-4f, "高对比禁用渐变胶囊");
    CheckNear(dark_tokens.island.surface.a, 1.0f, 1e-4f, "灵动岛材质同样退化为系统色");
    Check(dark_tokens.island.surface.r == dark_tokens.surface.glass.r &&
              dark_tokens.island.surface.a == dark_tokens.surface.glass.a,
          "高对比下灵动岛仍与主表面同源");

    // 浅底深字：极性反转，文字与背景仍在系统对上
    gw::HighContrastColors light;
    light.enabled = true;
    light.window = rgba(1.0f, 1.0f, 1.0f);
    light.window_text = rgba(0.0f, 0.0f, 0.0f);
    light.gray_text = rgba(0.6f, 0.6f, 0.6f);
    const gw::ThemeTokens light_tokens = gw::HighContrastTokens(base, light);
    Check(light_tokens.tone == gw::Tone::Light, "浅底高对比令牌为浅色调");
    const float light_ratio = gw::contrast::ContrastRatio(
        gw::contrast::RelativeLuminance(light_tokens.ink.primary),
        gw::contrast::RelativeLuminance(light_tokens.surface.glass));
    Check(light_ratio >= 7.0f, "浅底高对比主文字对比度不低于 7:1");
    CheckNear(light_tokens.ink.tertiary.r, 0.0f, 1e-4f,
              "浅底灰字对比不足时三级墨退回主墨");

    // 系统灰字本身达标时保留层级，而不是一律压成主墨
    gw::HighContrastColors readable_gray = dark;
    readable_gray.gray_text = rgba(0.75f, 0.75f, 0.75f);
    const gw::ThemeTokens gray_tokens = gw::HighContrastTokens(base, readable_gray);
    CheckNear(gray_tokens.ink.tertiary.r, 0.75f, 1e-4f,
              "系统灰字达标时保留三级墨层级");

    // 纯函数：同一系统色快照重复映射必须完全一致；更换背景必须得到不同材质
    Check(gw::SameTokens(gw::HighContrastTokens(base, dark),
                         gw::HighContrastTokens(base, dark)),
          "高对比映射必须为纯函数");
    Check(!gw::SameTokens(gw::HighContrastTokens(base, dark),
                          gw::HighContrastTokens(base, light)),
          "不同系统色必须得到不同材质令牌");
}

void TestReflectionTheme() {
    const gw::ThemeTokens dock = gw::ResolveTheme(
        gw::ThemeKind::Reflection, gw::Tone::Dark, gw::SurfaceRole::Dock);
    Check(dock.surface.glass.a < 0.001f, "浮影任务栏不得铺任何背景");
    Check(dock.surface.border.a < 0.001f, "浮影任务栏不得保留可见边框");
    Check(dock.surface.grain_alpha < 0.001f, "浮影任务栏不得有颗粒");
    Check(dock.surface.reflection_alpha > 0.05f, "浮影任务栏必须启用图标倒影");
    Check(dock.surface.reflection_height > 0.2f, "浮影倒影必须具有可见高度");
    Check(dock.ink.primary.a > 0.9f, "浮影任务栏仍必须保留可读墨色");

    const gw::ThemeTokens island = gw::ResolveTheme(
        gw::ThemeKind::Reflection, gw::Tone::Dark, gw::SurfaceRole::IslandCapsule);
    Check(island.island.surface.a > 0.2f, "浮影主题灵动岛必须保持光感玻璃");
    const gw::ThemeTokens menu = gw::ResolveTheme(
        gw::ThemeKind::Reflection, gw::Tone::Dark, gw::SurfaceRole::Menu);
    Check(menu.surface.glass.a > 0.4f, "浮影主题浮层必须保留可读背景");

    gw::ThemeKind parsed = gw::ThemeKind::Glass;
    Check(gw::ParseThemePreference(L"reflection", &parsed) &&
              parsed == gw::ThemeKind::Reflection,
          "浮影主题偏好键必须可解析");
    Check(std::wstring(gw::ThemePreferenceValue(gw::ThemeKind::Reflection)) ==
              L"reflection",
          "浮影主题偏好键必须稳定");
    Check(std::wstring(gw::ThemeDisplayName(gw::ThemeKind::Reflection)) == L"浮影",
          "浮影主题显示名必须正确");

    const gw::ThemeTokens glass = gw::ResolveTheme(
        gw::ThemeKind::Glass, gw::Tone::Dark, gw::SurfaceRole::Dock);
    const gw::ThemeTokens midway = gw::MixTokens(dock, glass, 0.5f);
    CheckNear(midway.surface.reflection_alpha, 0.10f, 0.002f,
              "浮影倒影强度必须参与主题过渡");
}

void TestPrismTheme() {
    // 棱镜主题材质恒为深色玻璃配浅墨：即使系统为浅色或调用方指定浅色也不翻转。
    const gw::ThemeTokens dock = gw::ResolveTheme(
        gw::ThemeKind::Prism, gw::Tone::Light, gw::SurfaceRole::Dock);
    Check(dock.tone == gw::Tone::Dark, "棱镜主题始终为深色玻璃配浅墨");
    CheckNear(dock.surface.glass.a, 0.10f, 0.002f, "棱镜底栏玻璃密度对齐既定基线");
    Check(dock.surface.glass.r == dock.surface.glass.g &&
              dock.surface.glass.g == dock.surface.glass.b,
          "棱镜玻璃必须无色中性");
    Check(dock.surface.blur, "棱镜底栏必须启用背板模糊");
    Check(dock.surface.grain_alpha < 0.001f, "棱镜材质不使用颗粒");
    Check(dock.surface.border.a > 0.25f, "棱镜边缘必须保留亮色发丝边");
    Check(dock.surface.rim_glow.a > 0.15f, "棱镜表面必须携带内沿柔光");
    Check(Luminance(dock.ink.primary) > 0.8f, "棱镜文字保持浅墨层级");
    Check(dock.interaction.hover.a < dock.interaction.selected.a &&
              dock.interaction.selected.a < dock.interaction.pressed.a,
          "棱镜悬停、选中与按压反馈逐级增强");
    Check(dock.interaction.chip.lead.a > dock.interaction.hover.a,
          "棱镜胶囊渐变起点高光必须强于底色");
    Check(dock.interaction.chip.tail.a > 0.03f &&
              dock.interaction.chip.tail.g > dock.interaction.chip.tail.r,
          "棱镜胶囊渐变终点必须带青色染色");
    Check(dock.interaction.chip.rim_top.a > dock.interaction.chip.rim_bottom.a &&
              dock.interaction.chip.rim_bottom.a > 0.0f,
          "棱镜胶囊内沿高光必须上亮下弱");

    const gw::ThemeTokens capsule = gw::ResolveTheme(
        gw::ThemeKind::Prism, gw::Tone::Dark, gw::SurfaceRole::IslandCapsule);
    const gw::ThemeTokens menu = gw::ResolveTheme(
        gw::ThemeKind::Prism, gw::Tone::Dark, gw::SurfaceRole::Menu);
    Check(capsule.island.surface.a > dock.surface.glass.a &&
              menu.surface.glass.a >= capsule.island.surface.a,
          "棱镜材质按底栏、灵动岛、浮层逐层加密，灵动岛只有一套表面");
    Check(capsule.island.fill.a > 0.0f && capsule.island.fill_strong.a > 0.0f,
          "棱镜灵动岛填充令牌必须可见");

    // 其余主题保持平色胶囊：渐变端点与内沿高光全透明，绘制层退化为原平色填充。
    const gw::ThemeTokens glass = gw::ResolveTheme(
        gw::ThemeKind::Glass, gw::Tone::Dark, gw::SurfaceRole::Dock);
    Check(glass.interaction.chip.lead.a < 0.001f && glass.surface.rim_glow.a < 0.001f,
          "非棱镜主题不得启用玻璃胶囊装饰");

    gw::ThemeKind parsed = gw::ThemeKind::Glass;
    Check(gw::ParseThemePreference(L"prism", &parsed) && parsed == gw::ThemeKind::Prism,
          "棱镜主题偏好键必须可解析");
    Check(std::wstring(gw::ThemePreferenceValue(gw::ThemeKind::Prism)) == L"prism",
          "棱镜主题偏好键必须稳定");
    Check(std::wstring(gw::ThemeDisplayName(gw::ThemeKind::Prism)) == L"棱镜",
          "棱镜主题显示名必须正确");

    const gw::ThemeTokens matte = gw::MatteFallback(dock);
    Check(!matte.surface.blur && matte.surface.glass.a > dock.surface.glass.a,
          "棱镜哑光回退必须关闭模糊并提高密度");

    const gw::ThemeTokens midway = gw::MixTokens(dock, glass, 0.5f);
    CheckNear(midway.interaction.chip.lead.a, 0.08f, 0.002f,
              "棱镜胶囊高光必须参与主题过渡");
    CheckNear(midway.surface.rim_glow.a, 0.15f, 0.002f,
              "棱镜内沿柔光必须参与主题过渡");
    Check(!gw::SameTokens(dock, midway), "过渡状态必须与端点令牌可区分");
}

// 单一材质设计：灵动岛只有一套表面，胶囊与展开面板共用同一令牌；
// 不存在文字底板、双色指示或按形态切换的第二套背景。
void TestThemeSingleDesign() {
    Check(static_cast<int>(gw::SurfaceRole::Dock) == 0 &&
              static_cast<int>(gw::SurfaceRole::IslandCapsule) == 1 &&
              static_cast<int>(gw::SurfaceRole::Menu) == 2 &&
              static_cast<int>(gw::SurfaceRole::Tooltip) == 3 &&
              static_cast<int>(gw::SurfaceRole::Preview) == 4,
          "表面角色必须恰好五类且不存在独立的展开面板角色");
    for (const gw::ThemeKind kind : {gw::ThemeKind::Glass, gw::ThemeKind::Frost,
                                     gw::ThemeKind::Prism, gw::ThemeKind::Reflection}) {
        for (const gw::Tone tone : {gw::Tone::Dark, gw::Tone::Light}) {
            const gw::ThemeTokens island =
                gw::ResolveTheme(kind, tone, gw::SurfaceRole::IslandCapsule);
            // 灵动岛壳体令牌与表面材质逐通道同源，展开时只改变几何，不更换材质。
            Check(island.island.surface.r == island.surface.glass.r &&
                      island.island.surface.g == island.surface.glass.g &&
                      island.island.surface.b == island.surface.glass.b &&
                      island.island.surface.a == island.surface.glass.a,
                  "灵动岛壳体令牌必须与表面材质逐通道一致");
            const gw::IslandPalette view = gw::MakeIslandPaletteView(island);
            Check(view.surface.a == island.island.surface.a &&
                      view.glass.a == island.island.surface.a,
                  "灵动岛绘制视图必须忠实映射唯一表面材质");
            Check(island.surface.glass.r == island.surface.glass.g &&
                      island.surface.glass.g == island.surface.glass.b,
                  "灵动岛材质必须为中性灰");
            Check(island.interaction.indicator.a > 0.5f,
                  "运行指示必须为单一可见颜色");
            // 缩略图宿主是 GDI 不透明底色：必须为中性灰，不得引入彩色或半透。
            Check(island.surface.well.a >= 0.999f, "缩略图宿主底色必须完全不透明");
            Check(island.surface.well.r == island.surface.well.g &&
                      island.surface.well.g == island.surface.well.b,
                  "缩略图宿主底色必须为中性灰");
            // 频谱五条必须自带可辨色带：三段令牌不透明可用，两端存在明显色差；
            // 绘制层只按条序插值，不允许回退到单一墨色
            const float band_span =
                std::abs(view.spectrum_lead.r - view.spectrum_tail.r) +
                std::abs(view.spectrum_lead.g - view.spectrum_tail.g) +
                std::abs(view.spectrum_lead.b - view.spectrum_tail.b);
            Check(view.spectrum_lead.a > 0.9f && view.spectrum_tail.a > 0.9f &&
                      view.spectrum_crest.a > 0.9f,
                  "频谱色带令牌必须不透明可用");
            Check(band_span > 0.2f, "频谱色带两端必须存在可辨色差");
        }
    }
    // 透明主题的灵动岛保持通透玻璃，不因展开而换成致密深色板。
    for (const gw::ThemeKind kind :
         {gw::ThemeKind::Glass, gw::ThemeKind::Prism, gw::ThemeKind::Reflection}) {
        for (const gw::Tone tone : {gw::Tone::Dark, gw::Tone::Light}) {
            const gw::ThemeTokens island =
                gw::ResolveTheme(kind, tone, gw::SurfaceRole::IslandCapsule);
            Check(island.surface.glass.a >= 0.28f && island.surface.glass.a <= 0.36f,
                  "透明主题灵动岛必须保持通透玻璃材质");
            Check(island.interaction.indicator.r == island.ink.secondary.r &&
                      island.interaction.indicator.g == island.ink.secondary.g &&
                      island.interaction.indicator.b == island.ink.secondary.b,
                  "透明主题运行指示必须使用单一副墨颜色");
        }
    }
    // 磨砂主题灵动岛与浮层同为材质自承托，不出现两套密度。
    for (const gw::Tone tone : {gw::Tone::Dark, gw::Tone::Light}) {
        const gw::ThemeTokens capsule =
            gw::ResolveTheme(gw::ThemeKind::Frost, tone, gw::SurfaceRole::IslandCapsule);
        const gw::ThemeTokens menu =
            gw::ResolveTheme(gw::ThemeKind::Frost, tone, gw::SurfaceRole::Menu);
        CheckNear(capsule.surface.glass.a, menu.surface.glass.a, 0.0005f,
                  "磨砂主题灵动岛与浮层必须使用同一材质密度");
        Check(capsule.interaction.indicator.r == capsule.ink.primary.r &&
                  capsule.interaction.indicator.g == capsule.ink.primary.g &&
                  capsule.interaction.indicator.b == capsule.ink.primary.b,
              "磨砂主题运行指示必须使用单一主墨颜色");
    }

    // 已打开浮层的主题刷新：菜单、提示与预览只按角色令牌重算调色板，
    // 同一令牌必须得到完全一致的绘制视图，切换主题则材质与墨色立即变化；
    // 该路径不触碰窗口几何，不存在重建闪烁。
    for (const gw::SurfaceRole role :
         {gw::SurfaceRole::Menu, gw::SurfaceRole::Tooltip, gw::SurfaceRole::Preview}) {
        const gw::Palette glass = gw::MakeWindowPalette(
            gw::ResolveTheme(gw::ThemeKind::Glass, gw::Tone::Dark, role));
        const gw::Palette frost = gw::MakeWindowPalette(
            gw::ResolveTheme(gw::ThemeKind::Frost, gw::Tone::Dark, role));
        const gw::Palette repeated = gw::MakeWindowPalette(
            gw::ResolveTheme(gw::ThemeKind::Glass, gw::Tone::Dark, role));
        Check(glass.glass_overlay.a == repeated.glass_overlay.a &&
                  glass.glass_overlay.r == repeated.glass_overlay.r &&
                  glass.text_primary.r == repeated.text_primary.r &&
                  glass.grain_alpha == repeated.grain_alpha,
              "同一令牌重复刷新必须得到完全一致的浮层调色板");
        Check(glass.glass_overlay.a != frost.glass_overlay.a ||
                  glass.grain_alpha != frost.grain_alpha ||
                  glass.text_primary.r != frost.text_primary.r,
              "主题切换必须改变已打开浮层的材质与墨色");
        Check(frost.well.a >= 0.999f, "浮层宿主底色保持不透明且可直接落盘到宿主");
    }
}

void TestThemeTokenInitialization() {
    // 所有主题/色调/表面角色解析出的令牌颜色字段必须是确定且有效的归一化值，
    // 防止任一分支遗漏颜色赋值后把栈上未初始化值带进绘制与过渡。
    for (const gw::ThemeKind kind : {gw::ThemeKind::Glass, gw::ThemeKind::Frost,
                                     gw::ThemeKind::Prism, gw::ThemeKind::Reflection}) {
        for (const gw::Tone tone : {gw::Tone::Dark, gw::Tone::Light}) {
            for (const gw::SurfaceRole role :
                 {gw::SurfaceRole::Dock, gw::SurfaceRole::IslandCapsule,
                  gw::SurfaceRole::Menu, gw::SurfaceRole::Tooltip,
                  gw::SurfaceRole::Preview}) {
                const gw::ThemeTokens tokens = gw::ResolveTheme(kind, tone, role);
                bool valid = true;
                gw::VisitThemeTokens(tokens, [&valid](const auto& field) {
                    using Field = std::decay_t<decltype(field)>;
                    if constexpr (std::is_same_v<Field, D2D1_COLOR_F>) {
                        const float channels[] = {field.r, field.g, field.b, field.a};
                        for (const float channel : channels) {
                            valid = valid && std::isfinite(channel) && channel >= 0.0f &&
                                    channel <= 1.0f;
                        }
                    }
                });
                Check(valid, "令牌所有颜色字段必须为确定有效值");
            }
        }
    }
    for (const gw::Tone tone : {gw::Tone::Dark, gw::Tone::Light}) {
        const gw::ThemeTokens dock =
            gw::ResolveTheme(gw::ThemeKind::Reflection, tone, gw::SurfaceRole::Dock);
        Check(dock.surface.rim_glow.r == 0.0f && dock.surface.rim_glow.g == 0.0f &&
                  dock.surface.rim_glow.b == 0.0f && dock.surface.rim_glow.a == 0.0f,
              "浮影任务栏不得携带内沿柔光");
    }
}

void TestThemeCatalog() {
    // 主题数量恒为 4 且枚举顺序冻结：任何新增主题都必须同时更新本用例与单一材质用例。
    Check(static_cast<int>(gw::ThemeKind::Glass) == 0 &&
              static_cast<int>(gw::ThemeKind::Frost) == 1 &&
              static_cast<int>(gw::ThemeKind::Prism) == 2 &&
              static_cast<int>(gw::ThemeKind::Reflection) == 3,
          "主题枚举必须恰好四套且顺序冻结");
    std::vector<std::wstring> names;
    for (const gw::ThemeKind kind : {gw::ThemeKind::Glass, gw::ThemeKind::Frost,
                                     gw::ThemeKind::Prism, gw::ThemeKind::Reflection}) {
        const std::wstring name = gw::ThemeDisplayName(kind);
        Check(!name.empty(), "每套主题必须有显示名");
        Check(std::find(names.begin(), names.end(), name) == names.end(),
              "主题显示名必须互不重复");
        names.push_back(name);
        gw::ThemeKind parsed = gw::ThemeKind::Glass;
        Check(gw::ParseThemePreference(gw::ThemePreferenceValue(kind), &parsed) &&
                  parsed == kind,
              "主题偏好键必须可完整往返");
    }
    Check(names.size() == 4, "主题目录必须恰好四套");
    gw::ThemeKind rejected = gw::ThemeKind::Glass;
    Check(!gw::ParseThemePreference(L"adaptive", &rejected) &&
              rejected == gw::ThemeKind::Glass,
          "自适应主题已删除，偏好键必须被拒绝");
    Check(!gw::ParseThemePreference(L"adaptive", nullptr),
          "空输出指针必须被拒绝");
    // 解析为纯函数：同一输入两次解析必须全字段一致。
    for (const gw::ThemeKind kind : {gw::ThemeKind::Glass, gw::ThemeKind::Frost,
                                     gw::ThemeKind::Prism, gw::ThemeKind::Reflection}) {
        for (const gw::Tone tone : {gw::Tone::Dark, gw::Tone::Light}) {
            for (const gw::SurfaceRole role :
                 {gw::SurfaceRole::Dock, gw::SurfaceRole::IslandCapsule,
                  gw::SurfaceRole::Menu, gw::SurfaceRole::Tooltip,
                  gw::SurfaceRole::Preview}) {
                Check(gw::SameTokens(gw::ResolveTheme(kind, tone, role),
                                     gw::ResolveTheme(kind, tone, role)),
                      "同一输入两次解析必须得到相同令牌");
            }
        }
    }
}

void TestThemeTransition() {
    const gw::ThemeTokens glass =
        gw::ResolveTheme(gw::ThemeKind::Glass, gw::Tone::Dark, gw::SurfaceRole::Menu);
    const gw::ThemeTokens frost =
        gw::ResolveTheme(gw::ThemeKind::Frost, gw::Tone::Dark, gw::SurfaceRole::Menu);
    gw::ThemeTransition transition;
    transition.Snap(glass);
    transition.Start(frost, 1.0, true);
    Check(transition.active(1.05), "过渡开始后必须处于活动状态");
    const gw::ThemeTokens middle = transition.Sample(1.13);
    Check(middle.surface.blur, "过渡期间模糊先挂后摘");
    CheckNear(middle.surface.grain_color.r, frost.surface.grain_color.r, 0.001f,
              "颗粒颜色必须直接跟随目标，避免逐帧重建瓦片");
    CheckNear(middle.surface.grain_color.b, frost.surface.grain_color.b, 0.001f,
              "颗粒颜色必须直接跟随目标，避免逐帧重建瓦片");
    const auto quantized = [](float value) {
        return std::abs(value * 255.0f - std::round(value * 255.0f)) < 0.001f;
    };
    Check(quantized(middle.surface.glass.a) && quantized(middle.ink.primary.r),
          "过渡采样必须量化到 8bit");
    Check(!transition.active(2.0), "过渡结束后必须停止");
    const gw::ThemeTokens finished = transition.Sample(2.0);
    Check(gw::SameTokens(finished, frost), "过渡终点必须精确等于目标令牌");

    transition.Start(glass, 3.0, true);
    const gw::ThemeTokens before = transition.Sample(3.1);
    transition.Start(glass, 3.1, true);
    const gw::ThemeTokens after = transition.Sample(3.1);
    Check(gw::SameTokens(before, after), "反向过渡必须从当前值接续");
}

void TestPreferencesAppearance(const std::filesystem::path& root) {
    const std::wstring path = (root / L"appearance.txt").wstring();
    {
        gw::Preferences preferences;
        preferences.appearance = L"frost";
        Check(preferences.Save(path), "主题偏好写入成功");
    }
    {
        gw::Preferences preferences;
        Check(preferences.Load(path) == gw::store::ReadStatus::Ok, "主题偏好读取成功");
        Check(preferences.appearance == L"frost", "主题偏好往返一致");
    }
    {
        const std::wstring invalid = (root / L"appearance-invalid.txt").wstring();
        Check(gw::store::WriteLines(invalid, {L"glasswing.preferences/1",
                                              L"appearance=neon"}),
              "非法主题值写入成功");
        gw::Preferences preferences;
        Check(preferences.Load(invalid) == gw::store::ReadStatus::Ok, "非法主题值仍可读取");
        Check(preferences.appearance == L"glass", "非法主题值必须回退默认");
    }
    {
        const std::wstring reflection_path = (root / L"appearance-reflection.txt").wstring();
        gw::Preferences preferences;
        preferences.appearance = L"reflection";
        Check(preferences.Save(reflection_path), "浮影主题偏好写入成功");
        gw::Preferences loaded;
        Check(loaded.Load(reflection_path) == gw::store::ReadStatus::Ok,
              "浮影主题偏好读取成功");
        Check(loaded.appearance == L"reflection", "浮影主题偏好必须被持久化接受");
    }
}

void TestDropFilesBuffer() {
    std::vector<std::uint8_t> bytes;
    Check(!gw::BuildDropFilesBuffer({}, &bytes), "空文件列表无法构造拖放载荷");
    Check(!gw::BuildDropFilesBuffer({L""}, &bytes), "仅空字符串同样被拒绝");

    Check(gw::BuildDropFilesBuffer({L"C:\\dir\\", L"D:\\a.txt", L"\\\\server\\share\\"}, &bytes),
          "多路径载荷构造成功");
    const auto* drop = reinterpret_cast<const DROPFILES*>(bytes.data());
    Check(drop->pFiles == sizeof(DROPFILES), "路径区紧跟在 DROPFILES 头之后");
    Check(drop->fWide == TRUE && drop->pt.x == 0 && drop->pt.y == 0 && drop->fNC == FALSE,
          "载荷声明宽字符、无偏移与注释");
    std::vector<std::wstring> parsed;
    const wchar_t* cursor = reinterpret_cast<const wchar_t*>(bytes.data() + drop->pFiles);
    while (*cursor != L'\0') {
        parsed.emplace_back(cursor);
        cursor += parsed.back().size() + 1;
    }
    Check(parsed.size() == 3, "三条路径全部写入");
    Check(parsed.size() == 3 && parsed[0] == L"C:\\dir", "目录尾随分隔符被裁剪");
    Check(parsed.size() == 3 && parsed[1] == L"D:\\a.txt", "普通文件路径保持原样");
    Check(parsed.size() == 3 && parsed[2] == L"\\\\server\\share\\", "UNC 共享根不被裁剪");
    // 循环停在末尾填充的 NUL 上，cursor 之后恰好是缓冲区末尾才算双 NUL 收尾
    const auto* path_end = reinterpret_cast<const wchar_t*>(bytes.data() + bytes.size());
    Check(parsed.size() == 3 && cursor[0] == L'\0' && cursor + 1 == path_end,
          "路径区以双 NUL 结尾");

    Check(gw::BuildDropFilesBuffer({L"C:\\", L"C:", L"\\\\?\\C:\\dir\\"}, &bytes),
          "根与扩展前缀载荷构造成功");
    const auto* roots = reinterpret_cast<const DROPFILES*>(bytes.data());
    const wchar_t* root_cursor = reinterpret_cast<const wchar_t*>(bytes.data() + roots->pFiles);
    std::vector<std::wstring> root_paths;
    while (*root_cursor != L'\0') {
        root_paths.emplace_back(root_cursor);
        root_cursor += root_paths.back().size() + 1;
    }
    Check(root_paths.size() == 3, "三条边界路径全部写入");
    Check(root_paths.size() == 3 && root_paths[0] == L"C:\\", "盘符根保留尾部分隔符");
    Check(root_paths.size() == 3 && root_paths[1] == L"C:", "盘符相对路径不被裁剪");
    Check(root_paths.size() == 3 && root_paths[2] == L"\\\\?\\C:\\dir\\",
          "扩展前缀路径原样透传");
}

void TestFileDropDataObject() {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDataObject> data = gw::CreateFileDropData({L"C:\\temp\\雨.txt"});
    Check(data != nullptr, "拖放数据对象创建成功");

    FORMATETC format{};
    format.cfFormat = CF_HDROP;
    format.dwAspect = DVASPECT_CONTENT;
    format.lindex = -1;
    format.tymed = TYMED_HGLOBAL;
    STGMEDIUM medium{};
    Check(data->GetData(&format, &medium) == S_OK, "CF_HDROP 可以取出");
    const std::vector<std::wstring> parsed = gw::PathsFromDataObject(data.Get());
    Check(parsed.size() == 1 && parsed[0] == L"C:\\temp\\雨.txt", "拖放载荷往返解析一致");

    STGMEDIUM second{};
    Check(data->GetData(&format, &second) == S_OK && second.hGlobal != medium.hGlobal,
          "每次 GetData 返回独立句柄");
    Check(medium.pUnkForRelease == nullptr && second.pUnkForRelease == nullptr,
          "介质不携带释放代理");
    ReleaseStgMedium(&medium);
    ReleaseStgMedium(&second);

    Check(data->GetData(nullptr, &medium) == E_INVALIDARG, "空格式指针被拒绝");
    FORMATETC bad = format;
    bad.lindex = 2;
    Check(data->GetData(&bad, &medium) == DV_E_LINDEX, "非法索引被拒绝");
    bad = format;
    bad.dwAspect = DVASPECT_THUMBNAIL;
    Check(data->GetData(&bad, &medium) == DV_E_DVASPECT, "非法切面被拒绝");
    bad = format;
    bad.tymed = TYMED_ISTREAM;
    Check(data->GetData(&bad, &medium) == DV_E_TYMED, "非法介质被拒绝");
    bad = format;
    bad.cfFormat = 0xC123;
    Check(data->GetData(&bad, &medium) == DV_E_FORMATETC, "未知格式被拒绝");
    Check(data->QueryGetData(&format) == S_OK, "QueryGetData 与 GetData 一致");
    Check(data->QueryGetData(nullptr) == E_INVALIDARG, "QueryGetData 拒绝空指针");

    IEnumFORMATETC* formats = nullptr;
    Check(data->EnumFormatEtc(DATADIR_GET, &formats) == S_OK && formats != nullptr,
          "枚举器创建成功");
    if (formats != nullptr) {
        FORMATETC entry{};
        ULONG count = 0;
        Check(formats->Next(1, &entry, &count) == S_OK && count == 1 && entry.cfFormat == CF_HDROP,
              "只向目标宣告 CF_HDROP");
        formats->Release();
    }
    IEnumFORMATETC* set_dir = nullptr;
    Check(data->EnumFormatEtc(DATADIR_SET, &set_dir) == E_NOTIMPL, "不支持写入方向的枚举");

    // 移动回执：接受记录并归还介质，源据此决定是否代为删除原数据
    STGMEDIUM receipt{};
    receipt.tymed = TYMED_HGLOBAL;
    receipt.hGlobal = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
    Check(receipt.hGlobal != nullptr, "回执介质分配成功");
    if (receipt.hGlobal != nullptr) {
        auto* value = static_cast<DWORD*>(GlobalLock(receipt.hGlobal));
        Check(value != nullptr, "回执介质可锁定");
        if (value != nullptr) {
            *value = DROPEFFECT_MOVE;
            GlobalUnlock(receipt.hGlobal);
        }
        FORMATETC performed{};
        performed.cfFormat =
            static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_PERFORMEDDROPEFFECT));
        performed.dwAspect = DVASPECT_CONTENT;
        performed.lindex = -1;
        performed.tymed = TYMED_HGLOBAL;
        Check(data->SetData(&performed, &receipt, TRUE) == S_OK, "移动回执被接收");
    }
    // 私有格式契约：壳拖拽助手依赖 SetData 存入、GetData 取回、枚举宣告，
    // 任一环节拒绝都会让拖拽图像无法传递
    {
        const CLIPFORMAT private_format =
            static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"Glasswing.Test.Private"));
        STGMEDIUM stored{};
        stored.tymed = TYMED_HGLOBAL;
        stored.hGlobal = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD) * 2);
        Check(stored.hGlobal != nullptr, "私有格式介质分配成功");
        if (stored.hGlobal != nullptr) {
            auto* value = static_cast<DWORD*>(GlobalLock(stored.hGlobal));
            if (value != nullptr) {
                value[0] = 0x11223344;
                GlobalUnlock(stored.hGlobal);
            }
            FORMATETC private_etc{};
            private_etc.cfFormat = private_format;
            private_etc.dwAspect = DVASPECT_CONTENT;
            private_etc.lindex = -1;
            private_etc.tymed = TYMED_HGLOBAL;
            Check(data->SetData(&private_etc, &stored, TRUE) == S_OK, "私有格式被接收");
            Check(data->QueryGetData(&private_etc) == S_OK, "私有格式可查询");
            STGMEDIUM returned{};
            Check(data->GetData(&private_etc, &returned) == S_OK &&
                      returned.tymed == TYMED_HGLOBAL,
                  "私有格式可取回");
            if (returned.hGlobal != nullptr) {
                const auto* out = static_cast<const DWORD*>(GlobalLock(returned.hGlobal));
                Check(out != nullptr && out[0] == 0x11223344, "私有格式内容一致");
                if (out != nullptr) {
                    GlobalUnlock(returned.hGlobal);
                }
            }
            ReleaseStgMedium(&returned);
            IEnumFORMATETC* all = nullptr;
            if (data->EnumFormatEtc(DATADIR_GET, &all) == S_OK && all != nullptr) {
                FORMATETC entry{};
                ULONG count = 0;
                bool found = false;
                while (all->Next(1, &entry, &count) == S_OK && count == 1) {
                    if (entry.cfFormat == private_format) {
                        found = true;
                    }
                }
                Check(found, "私有格式被枚举宣告");
                all->Release();
            }
        }
    }
    Check(data->SetData(&format, nullptr, TRUE) == E_INVALIDARG, "SetData 拒绝空介质");
}

// 引用计数介质（IStream）的存储格式：壳拖拽助手以此类介质注入拖拽影像，
// GetData 交付的副本必须独立持有流引用，否则消费者释放会把 stored_ 的流销毁
void TestStoredStreamMediumOwnership() {
    using Microsoft::WRL::ComPtr;
    const CLIPFORMAT stream_format =
        static_cast<CLIPFORMAT>(RegisterClipboardFormatW(L"Glasswing.Test.StreamMedium"));
    ComPtr<IDataObject> data = gw::CreateFileDropData({L"C:\\temp\\stream.txt"});
    Check(data != nullptr, "流介质用例：拖放数据对象创建成功");
    if (!data) {
        return;
    }
    ComPtr<IStream> stream;
    Check(SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) && stream != nullptr,
          "内存流创建成功");
    if (!stream) {
        return;
    }
    FORMATETC etc{};
    etc.cfFormat = stream_format;
    etc.dwAspect = DVASPECT_CONTENT;
    etc.lindex = -1;
    etc.tymed = TYMED_ISTREAM;
    STGMEDIUM stored{};
    stored.tymed = TYMED_ISTREAM;
    stored.pstm = stream.Detach();
    stored.pUnkForRelease = nullptr;
    Check(data->SetData(&etc, &stored, TRUE) == S_OK, "IStream 介质私有格式被接收");

    STGMEDIUM first{};
    Check(data->GetData(&etc, &first) == S_OK && first.tymed == TYMED_ISTREAM &&
              first.pstm != nullptr,
          "IStream 介质可取回");
    Check(first.pUnkForRelease == nullptr, "IStream 副本不借用数据对象的释放代理");
    if (first.pstm != nullptr) {
        // stored_ 原始引用 + 副本引用 = 2；AddRef 返回 3 证明 GetData 已独立增加引用
        Check(first.pstm->AddRef() == 3, "GetData 为 IStream 副本独立增加引用");
        first.pstm->Release();
    }
    ReleaseStgMedium(&first);

    // 副本释放后 stored_ 的流仍须存活：再次取回并可寻址
    STGMEDIUM second{};
    Check(data->GetData(&etc, &second) == S_OK && second.pstm != nullptr,
          "副本释放后存储流仍可再次取回");
    IStream* probe = second.pstm;
    if (probe != nullptr) {
        LARGE_INTEGER zero{};
        zero.QuadPart = 0;
        Check(SUCCEEDED(probe->Seek(zero, STREAM_SEEK_SET, nullptr)),
              "存储流在副本释放后仍存活可寻址");
        // 自行持有一个引用作为独立探针：stored_ 原始引用 + 副本引用 = 2
        Check(probe->AddRef() == 3, "探针取得存储流的额外引用");
    }
    ReleaseStgMedium(&second);
    // 数据对象析构只释放 stored_ 的那一份引用，不得多释放或泄漏
    data.Reset();
    if (probe != nullptr) {
        Check(probe->AddRef() == 2, "数据对象销毁后仅探针持有存储流引用");
        probe->Release();
        probe->Release();
    }
}

void TestClassifyDropResult() {
    using gw::DragOutResult;
    Check(gw::ClassifyDropResult(DRAGDROP_S_DROP, DROPEFFECT_MOVE) == DragOutResult::Move,
          "落下并移动");
    Check(gw::ClassifyDropResult(DRAGDROP_S_DROP, DROPEFFECT_COPY) == DragOutResult::Copy,
          "落下并复制");
    Check(gw::ClassifyDropResult(DRAGDROP_S_DROP, DROPEFFECT_MOVE | DROPEFFECT_SCROLL) ==
              DragOutResult::Move,
          "附加滚动位不改变移动判定");
    Check(gw::ClassifyDropResult(DRAGDROP_S_DROP, DROPEFFECT_COPY | DROPEFFECT_MOVE) ==
              DragOutResult::Copy,
          "复制与移动同时声明时按复制保守处理");
    Check(gw::ClassifyDropResult(DRAGDROP_S_DROP, DROPEFFECT_NONE) == DragOutResult::Cancelled,
          "落下但无效果视为取消");
    Check(gw::ClassifyDropResult(DRAGDROP_S_CANCEL, DROPEFFECT_MOVE) == DragOutResult::Cancelled,
          "取消优先于效果位");
    Check(gw::ClassifyDropResult(E_OUTOFMEMORY, DROPEFFECT_MOVE) == DragOutResult::Failed,
          "错误码优先于效果位");
    Check(gw::ClassifyDropResult(S_OK, DROPEFFECT_LINK) == DragOutResult::Cancelled,
          "仅链接时条目保留");
}

void TestConfirmSourceMoved() {
    using gw::PathPresence;
    {
        gw::SourceMoveOps ops;
        ops.presence = [](const std::wstring&) { return PathPresence::Present; };
        ops.remove = [](const std::wstring&) { return true; };
        Check(!gw::ConfirmSourceMoved({L"C:\\a"}, false, ops),
              "目标未声明删除义务时绝不删除源数据");
    }
    {
        bool removed = false;
        gw::SourceMoveOps ops;
        ops.presence = [&](const std::wstring&) {
            return removed ? PathPresence::Absent : PathPresence::Present;
        };
        ops.remove = [&](const std::wstring&) {
            removed = true;
            return true;
        };
        Check(gw::ConfirmSourceMoved({L"C:\\a"}, true, ops), "目标要求时源删除原数据");
    }
    {
        gw::SourceMoveOps ops;
        ops.presence = [](const std::wstring&) { return PathPresence::Absent; };
        ops.remove = [](const std::wstring&) { return false; };
        Check(gw::ConfirmSourceMoved({L"C:\\a"}, false, ops), "原数据已被移走时直接确认");
    }
    {
        gw::SourceMoveOps ops;
        ops.presence = [](const std::wstring&) { return PathPresence::Unknown; };
        ops.remove = [](const std::wstring&) { return true; };
        Check(!gw::ConfirmSourceMoved({L"\\\\offline\\share\\a"}, true, ops),
              "存在性查询失败时保守失败");
    }
    {
        gw::SourceMoveOps ops;
        ops.presence = [](const std::wstring&) { return PathPresence::Present; };
        ops.remove = [](const std::wstring&) { return true; };
        Check(!gw::ConfirmSourceMoved({L"C:\\a"}, true, ops), "删除后复核仍存在时失败");
    }
}

void TestClassifyRowDrag() {
    using gw::RowDragIntent;
    Check(gw::ClassifyRowDrag(0.0f, 8.0f, false, 0.0f, false) == RowDragIntent::Scroll,
          "面板内纵向拖动进入滚动");
    Check(gw::ClassifyRowDrag(3.0f, 4.0f, false, 0.0f, false) == RowDragIntent::None,
          "位移不足时不产生手势");
    Check(gw::ClassifyRowDrag(20.0f, 3.0f, true, 2.0f, false) == RowDragIntent::DragOut,
          "指针离开面板即转入拖出");
    Check(gw::ClassifyRowDrag(0.0f, 30.0f, false, 0.0f, true) == RowDragIntent::Scroll,
          "滚动中面板内继续滚动");
    Check(gw::ClassifyRowDrag(0.0f, 40.0f, true, 10.0f, true) == RowDragIntent::Scroll,
          "滚动中出界但外移不足时继续滚动");
    Check(gw::ClassifyRowDrag(0.0f, 60.0f, true, 30.0f, true) == RowDragIntent::DragOut,
          "滚动中出界后继续外移转入拖出");
    Check(gw::ClassifyRowDrag(0.0f, 20.0f, true, 1.0f, false) == RowDragIntent::DragOut,
          "重新出界后按本次起点判定拖出");
}

void TestFileDisplayName() {
    using gw::island_draw::FileDisplayName;
    Check(FileDisplayName(L"C:\\dir\\报告.docx") == L"报告.docx",
          "完整显示文件名与后缀");
    Check(FileDisplayName(L"C:\\dir\\notes") == L"notes", "无后缀文件保持原样");
    Check(FileDisplayName(L"C:\\dir\\.gitignore") == L".gitignore", "点文件保留完整名");
    Check(FileDisplayName(L"C:\\dir\\archive.tar.gz") == L"archive.tar.gz",
          "多段后缀完整保留");
    Check(FileDisplayName(L"C:\\projects\\v1.2") == L"v1.2", "带点目录名保留完整名称");
    Check(FileDisplayName(L"C:\\") == L"C:\\", "盘符根保留原路径");
    Check(FileDisplayName(L"C:\\dir\\") == L"dir", "目录路径去掉尾部分隔符后保留名称");
}

void TestClipboardRowText() {
    using gw::ClipEntry;
    using gw::ClipKind;
    const gw::i18n::Language previous = gw::i18n::CurrentLanguage();
    gw::i18n::SetCurrentLanguage(gw::i18n::Language::Chinese);

    ClipEntry text;
    text.kind = ClipKind::Text;
    text.preview = L"第一行预览";
    Check(gw::island_draw::ClipboardRowPrimaryText(text) == L"第一行预览",
          "文本条目直接使用内容预览");

    ClipEntry image;
    image.kind = ClipKind::Image;
    image.preview = L"图片 1920 × 1080";
    Check(gw::island_draw::ClipboardRowPrimaryText(image) == L"图片 1920 × 1080",
          "旧图片预览在中文下按尺寸重建");
    image.preview = L"800 × 600";
    Check(gw::island_draw::ClipboardRowPrimaryText(image) == L"图片 800 × 600",
          "中性图片预览补当前语言类型前缀");
    image.preview = L"图片";
    Check(gw::island_draw::ClipboardRowPrimaryText(image) == L"图片",
          "无法解析尺寸时保留原预览");

    ClipEntry files;
    files.kind = ClipKind::Files;
    files.files = {L"C:\\data\\report.pdf"};
    files.preview = L"任意旧文本";
    Check(gw::island_draw::ClipboardRowPrimaryText(files) == L"report.pdf",
          "单文件主文本由文件列表重建");
    files.files = {L"C:\\data\\report.pdf", L"C:\\data\\notes.txt", L"C:\\data\\plan.docx"};
    Check(gw::island_draw::ClipboardRowPrimaryText(files) == L"report.pdf 等 3 个文件",
          "多文件主文本按当前语言组合数量");

    gw::i18n::SetCurrentLanguage(gw::i18n::Language::English);
    image.preview = L"图片 1920 × 1080";
    Check(gw::island_draw::ClipboardRowPrimaryText(image) == L"Image 1920 × 1080",
          "旧图片预览在英文下重建");
    files.files = {L"C:\\data\\report.pdf", L"C:\\data\\notes.txt", L"C:\\data\\plan.docx"};
    Check(gw::island_draw::ClipboardRowPrimaryText(files) == L"report.pdf · 3 files",
          "多文件主文本英文数量格式");
    gw::i18n::SetCurrentLanguage(previous);
}

void TestDragGhostLayout() {
    using gw::drag_image::DragGhostLabelWidth;
    using gw::drag_image::DragGhostLayoutFor;
    Check(DragGhostLabelWidth(0.0f) == 36.0f, "空文本钳制在下限宽度");
    Check(DragGhostLabelWidth(4096.0f) == 168.0f, "超长文本钳制在上限宽度");
    Check(DragGhostLabelWidth(50.0f) == 70.0f, "常规文件名宽度为文本加两侧衬边");
    // 入参为原始测量文本宽：100 文本 → 标签 120 → 画布 128，衬边只加一次
    const gw::drag_image::DragGhostLayout layout = DragGhostLayoutFor(100.0f, 48);
    Check(layout.canvas.width() == 128.0f, "画布宽度容纳文件名文字与衬边");
    Check(layout.label.width() == 120.0f, "标签宽度只加一次两侧衬边");
    Check(layout.canvas.height() == 81.0f, "画布高度容纳图标位与文件名文字");
    Check(layout.icon.width() == 48.0f && layout.icon.height() == 48.0f,
          "图标位恒为 48dip 设计基准");
    Check(std::abs((layout.icon.left + layout.icon.right) * 0.5f -
                   layout.canvas.width() * 0.5f) < 0.01f,
          "图标位在画布中水平居中");
    Check(layout.label.top == layout.icon.bottom + 5.0f, "文件名文字紧随图标位");
    Check(layout.offset.x == 64 && layout.offset.y == 28,
          "光标锚点固定在图标中心而非整幅中心");
    const gw::drag_image::DragGhostLayout scaled = DragGhostLayoutFor(100.0f, 96);
    Check(scaled.offset.x == 128 && scaled.offset.y == 56,
          "锚点随图标像素尺寸等比缩放");
}

void TestFileGrid() {
    const gw::IslandMetrics expanded = gw::MetricsFor(gw::IslandState::Expanded);
    const gw::IslandLayout files = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Files, expanded.width, expanded.height, 8);
    Check(files.columns == 3, "暂存页为三列网格");
    CheckNear(files.row_height, 87.0f, 0.01f, "格子高度为 87dip");
    CheckNear(files.row_gap, 8.0f, 0.01f, "网格行间距为 8dip");

    Check(gw::GridRowCount(0, 3) == 0, "零条目没有网格行");
    Check(gw::GridRowCount(1, 3) == 1 && gw::GridRowCount(3, 3) == 1,
          "三格以内只有一行");
    Check(gw::GridRowCount(4, 3) == 2 && gw::GridRowCount(8, 3) == 3,
          "行数按上取整");
    Check(gw::GridRowCount(5, 0) == 0, "非网格页没有网格行");

    const gw::RectF cell0 = gw::GridCellRect(files, 0, 0.0f);
    CheckNear(cell0.left, files.list.left + 4.0f, 0.01f, "首格左侧留 4dip 内边");
    CheckNear(cell0.top, files.list.top, 0.01f, "首格顶对齐列表");
    CheckNear(cell0.width(), (files.list.width() - 8.0f - 16.0f) / 3.0f, 0.01f,
              "格宽由列表宽度派生");
    const gw::RectF cell2 = gw::GridCellRect(files, 2, 0.0f);
    CheckNear(cell2.right, files.list.right - 4.0f, 0.01f, "末列右缘贴齐网格内边");
    const gw::RectF cell3 = gw::GridCellRect(files, 3, 0.0f);
    CheckNear(cell3.left, cell0.left, 0.01f, "第二行首格回到首列");
    CheckNear(cell3.top, cell0.top + 87.0f + 8.0f, 0.01f, "第二行按行步长下移");

    // 命中与几何同源：可见两行内每个格子中心都反查回自身索引
    for (int index = 0; index < 6; ++index) {
        const gw::RectF cell = gw::GridCellRect(files, index, 0.0f);
        const int resolved = gw::GridIndexAt(files, (cell.left + cell.right) * 0.5f,
                                             (cell.top + cell.bottom) * 0.5f, 0.0f, 8);
        Check(resolved == index, "格子中心命中自身索引");
    }
    const gw::RectF cell5 = gw::GridCellRect(files, 5, 0.0f);
    Check(gw::GridIndexAt(files, cell5.right - 2.0f, cell5.bottom - 2.0f, 0.0f, 8) == 5,
          "格内右下角仍命中原格");
    Check(gw::GridIndexAt(files, cell0.right + 2.0f, cell0.bottom - 10.0f, 0.0f, 8) == 0,
          "缝隙前半归属左格");
    Check(gw::GridIndexAt(files, cell0.right + 6.0f, cell0.bottom - 10.0f, 0.0f, 8) == 0,
          "缝隙整段归属左格");
    // 末行空槽：8 个条目时第三行第三格为空，落在列表内的空槽得到列表空白
    Check(gw::GridIndexAt(files, files.list.left + 302.0f, files.list.top + 195.0f, 0.0f, 8) ==
              -1,
          "末行空槽不命中");
    Check(gw::GridIndexAt(files, files.list.left - 10.0f, cell0.top + 10.0f, 0.0f, 8) == -1,
          "列表之外不命中");
    Check(gw::GridIndexAt(files, cell0.left + 10.0f, files.list.top - 10.0f, 0.0f, 8) == -1,
          "列表上方不命中");
    Check(gw::GridIndexAt(files, cell0.left + 10.0f, cell0.top + 10.0f, 87.0f + 8.0f, 8) == 3,
          "滚动一行后同一位置命中下一行");
    Check(gw::GridIndexAt(files, cell0.left + 10.0f, cell0.top + 10.0f, 0.0f, 2) == 0,
          "条目数以内的索引有效");
    Check(gw::GridIndexAt(files, cell2.left + 10.0f, cell0.top + 10.0f, 0.0f, 2) == -1,
          "条目数之外的格子不命中");

    const gw::IslandLayout clipboard = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Clipboard, expanded.width, expanded.height, 8);
    Check(gw::ContentRowCount(files, 8) == 3, "网格页按行计内容");
    Check(gw::ContentRowCount(clipboard, 8) == 8, "列表页按条目计内容");

    CheckNear(gw::SnapScrollToRow(100.0f, 95.0f, 500.0f), 95.0f, 0.01f, "吸附到最近整行");
    CheckNear(gw::SnapScrollToRow(150.0f, 95.0f, 500.0f), 190.0f, 0.01f,
              "超过半行吸附到下一行");
    CheckNear(gw::SnapScrollToRow(-30.0f, 95.0f, 500.0f), 0.0f, 0.01f, "吸附不越过起点");
    CheckNear(gw::SnapScrollToRow(480.0f, 95.0f, 470.0f), 470.0f, 0.01f,
              "末段非整行时直接落到最大滚动");
    CheckNear(gw::SnapScrollToRow(42.0f, 0.0f, 100.0f), 42.0f, 0.01f, "无步长时不吸附");
}

void TestPreviewLayout() {
    using gw::ComputePreviewLayout;
    using gw::PreviewThumbSize;
    using gw::HitPreviewCard;
    using gw::HitPreviewClose;
    using gw::PreviewRectToPixels;
    using gw::PreviewVisibleCards;
    using gw::ReconcilePreviewWindows;

    Check(PreviewVisibleCards(1920.0f) == 4, "1920 宽工作区最多显示四张卡片");
    Check(PreviewVisibleCards(1366.0f) == 4, "1366 宽工作区显示四张卡片");
    Check(PreviewVisibleCards(1024.0f) == 4, "1024 宽工作区显示四张卡片");
    Check(PreviewVisibleCards(360.0f) == 1, "极窄工作区至少保留一张卡片");

    const auto single = ComputePreviewLayout(1, 0, 1920.0f);
    Check(single.cards.size() == 1 && single.visible_count == 1, "单窗口只有一张卡片");
    CheckNear(single.width_dip, 212.0f, 0.01f, "单窗口面板宽度等于抗锯齿边、内边距与一张卡片");
    CheckNear(single.height_dip, 156.0f, 0.01f, "面板高度按十六比九画面自适应");
    Check(!single.scrollable && single.scroll_max == 0, "单窗口不可滚动");

    const auto three = ComputePreviewLayout(3, 0, 1920.0f);
    CheckNear(three.width_dip, 8.0f + 12.0f + 3.0f * 192.0f + 2.0f * 6.0f, 0.01f,
              "三张卡片的面板宽度按固定间距展开");
    Check(three.cards.size() == 3 && three.cards[2].window_index == 2,
          "卡片按窗口下标顺序排布");

    const auto many = ComputePreviewLayout(12, 0, 1366.0f);
    Check(many.visible_count == 4 && many.scroll_max == 8 && many.scrollable,
          "窗口数超出可视数时进入横向滚动");
    Check(many.cards.front().window_index == 0 && many.cards.back().window_index == 3,
          "滚动起点决定首个与末尾可见窗口");

    const auto scrolled = ComputePreviewLayout(12, 8, 1366.0f);
    Check(scrolled.scroll_offset == 8 && scrolled.cards.front().window_index == 8,
          "滚动位移直接映射到可见窗口起点");
    const auto clamped = ComputePreviewLayout(12, 99, 1366.0f);
    Check(clamped.scroll_offset == 8, "滚动位移钳制到上限");

    const auto& middle = three.cards[1];
    const float center_x = (middle.card.left + middle.card.right) * 0.5f;
    const float center_y = (middle.card.top + middle.card.bottom) * 0.5f;
    Check(HitPreviewCard(three, center_x, center_y) == 1, "卡片中心命中对应窗口");
    Check(HitPreviewClose(three, (three.close.left + three.close.right) * 0.5f,
                          (three.close.top + three.close.bottom) * 0.5f),
          "面板右上角关闭区命中");
    Check(HitPreviewCard(three, (three.close.left + three.close.right) * 0.5f,
                         (three.close.top + three.close.bottom) * 0.5f) == -1,
          "关闭区不触发卡片切换");
    Check(HitPreviewCard(three, three.cards[0].card.right + 5.0f,
                         three.cards[0].card.top + 5.0f) == -1,
          "卡片之间的间距不命中");
    Check(HitPreviewCard(three, -1.0f, -1.0f) == -1, "面板之外不命中");

    const SIZE wide = PreviewThumbSize(SIZE{1920, 1080});
    Check(wide.cx == 192 && wide.cy == 108, "宽画面完整显示并填满最大画面框宽度");
    const SIZE classic = PreviewThumbSize(SIZE{800, 600});
    Check(classic.cx == 149 && classic.cy == 112, "四比三画面按高度完整显示");
    const SIZE tall = PreviewThumbSize(SIZE{600, 1200});
    Check(tall.cx == 56 && tall.cy == 112, "竖画面按高度完整显示");
    const SIZE invalid = PreviewThumbSize(SIZE{0, 0});
    Check(invalid.cx == 192 && invalid.cy == 108, "非法源尺寸退回十六比九默认值");
    Check(gw::IsIconicPlaceholderSize(SIZE{160, 28}), "最小化图标占位尺寸被识别");
    Check(!gw::IsIconicPlaceholderSize(SIZE{1000, 500}), "正常缓存帧尺寸不被误判");
    Check(!gw::IsIconicPlaceholderSize(SIZE{200, 113}), "小尺寸正常画面不被误判");

    const HWND first = reinterpret_cast<HWND>(static_cast<INT_PTR>(1));
    const HWND second = reinterpret_cast<HWND>(static_cast<INT_PTR>(2));
    const HWND third = reinterpret_cast<HWND>(static_cast<INT_PTR>(3));
    std::vector<gw::PreviewWindowEntry> order{{first, L"A"}, {second, L"B"}};
    const std::vector<gw::PreviewWindowEntry> incoming{
        {second, L"B2"}, {third, L"C"}, {first, L"A2"}};
    ReconcilePreviewWindows(order, incoming);
    Check(order.size() == 3, "窗口增删后卡片数量正确");
    Check(order[0].hwnd == first && order[0].title == L"A2", "既有卡片保持原序并更新标题");
    Check(order[1].hwnd == second && order[1].title == L"B2", "第二张卡片身份不变");
    Check(order[2].hwnd == third && order[2].title == L"C", "新窗口追加在末尾");

    const std::vector<gw::PreviewWindowEntry> reordered{{third, L"C"}, {first, L"A"}, {second, L"B"}};
    Check(gw::PreviewWindowSetEquals(order, reordered), "同一窗口集合判定与顺序无关");
    const std::vector<gw::PreviewWindowEntry> replaced{
        {first, L"A"}, {second, L"B"}, {reinterpret_cast<HWND>(4), L"D"}};
    Check(!gw::PreviewWindowSetEquals(order, replaced), "同数量但句柄替换判定为集合变化");
    Check(!gw::PreviewWindowSetEquals(order, {{first, L"A"}}), "数量变化判定为集合变化");

    const RECT pixels = PreviewRectToPixels(gw::RectF{10.0f, 10.0f, 110.0f, 60.0f}, 5, 7, 144);
    Check(pixels.left == 20 && pixels.top == 22 && pixels.right == 170 &&
              pixels.bottom == 97,
          "DIP 到像素换算包含原点偏移与 1.5 倍缩放");

    // 轮播缓存键：窗口、标题、DPI 任一变化都必须重测宽度并重置起点；
    // 尚未测量（缓存下标为 -1）同样必须进入测量路径
    using gw::PreviewMarqueeNeedsMeasure;
    Check(PreviewMarqueeNeedsMeasure(-1, L"", 0, 0, L"标题", 96),
          "未测量时必须测量");
    Check(!PreviewMarqueeNeedsMeasure(0, L"标题", 96, 0, L"标题", 96),
          "窗口、标题与 DPI 一致时沿用缓存");
    Check(PreviewMarqueeNeedsMeasure(0, L"标题", 96, 1, L"标题", 96),
          "窗口下标变化必须重测");
    Check(PreviewMarqueeNeedsMeasure(0, L"标题", 96, 0, L"新标题", 96),
          "标题变化必须重测");
    Check(PreviewMarqueeNeedsMeasure(0, L"标题", 96, 0, L"标题", 120),
          "DPI 变化必须重测");
    Check(PreviewMarqueeNeedsMeasure(0, L"标题", 0, 0, L"标题", 96),
          "零 DPI 缓存视为 96 之前未记录，必须重测");
    Check(!PreviewMarqueeNeedsMeasure(0, L"标题", 96, 0, L"标题", 0),
          "零 DPI 入参按 96 归一后与缓存一致");
    // 集合变化后旧下标可能指向另一窗口：失效缓存必须强制重测，不得沿用旧宽度
    Check(PreviewMarqueeNeedsMeasure(-1, L"旧标题", 144, 1, L"旧标题", 144),
          "集合变化后的失效缓存必须重测");
}

void TestOverlayPlacement() {
    const RECT work{0, 0, 1920, 1080};
    const RECT anchor{900, 1000, 940, 1040};
    // 常规锚点：水平居中于锚点上方，保留间距，矩形尺寸不被裁剪
    RECT rect = gw::PlaceOverlay(anchor, 300, 200, work, 8,
                                 gw::OverlayAnchorMode::AboveAnchor);
    Check(rect.right - rect.left == 300 && rect.bottom - rect.top == 200,
          "浮层尺寸原样保留");
    Check((rect.left + rect.right) / 2 == (anchor.left + anchor.right) / 2,
          "上方定位水平居中于锚点");
    Check(rect.bottom == anchor.top - 8, "上方定位保留固定间距");
    Check(rect.top >= work.top + 4 && rect.bottom <= work.bottom - 4,
          "常规浮层不越出工作区");

    // 上方空间不足：翻转到锚点下方
    const RECT low{900, 120, 940, 160};
    rect = gw::PlaceOverlay(low, 300, 200, work, 8, gw::OverlayAnchorMode::AboveAnchor);
    Check(rect.top == low.bottom + 8, "上方空间不足时翻转到锚点下方");

    // 靠近右缘：夹取到工作区内，矩形仍有效
    const RECT edge{1900, 1000, 1920, 1040};
    rect = gw::PlaceOverlay(edge, 300, 200, work, 8, gw::OverlayAnchorMode::AboveAnchor);
    Check(rect.right == work.right - 4, "越过右缘时夹取到工作区");

    // 高 DPI：同一 DIP 浮层按两倍像素尺寸定位，仍完整落在工作区内
    rect = gw::PlaceOverlay(anchor, 600, 400, work, 16,
                            gw::OverlayAnchorMode::AboveAnchor);
    Check(rect.right <= work.right - 4 && rect.top >= work.top + 4,
          "高 DPI 尺寸仍不越界");

    // 宽于工作区：贴左边界且不产生倒置矩形
    rect = gw::PlaceOverlay(anchor, 2000, 200, work, 8,
                            gw::OverlayAnchorMode::AboveAnchor);
    Check(rect.left == work.left + 4 && rect.right > rect.left,
          "超宽浮层贴左且矩形有效");

    // 上下文菜单：左上角对齐锚点；靠近右下缘时整体夹取
    const RECT menu_anchor{100, 100, 140, 140};
    rect = gw::PlaceOverlay(menu_anchor, 300, 200, work, 8,
                            gw::OverlayAnchorMode::AtAnchor);
    Check(rect.left == menu_anchor.left && rect.top == menu_anchor.top,
          "上下文菜单左上角对齐锚点");
    const RECT corner{1910, 1070, 1920, 1080};
    rect = gw::PlaceOverlay(corner, 300, 200, work, 8, gw::OverlayAnchorMode::AtAnchor);
    Check(rect.right <= work.right - 4 && rect.bottom <= work.bottom - 4,
          "上下文菜单同样夹取在工作区内");
}

}  // namespace

int main() {
    std::cout << "Glasswing tests\n";
    // 拖放数据对象的契约测试经过 OLE 接口，初始化与收尾必须成对
    const HRESULT ole = OleInitialize(nullptr);
    const auto root = TempRoot();
    TestStoreFormat(root);
    TestPinnedStore(root);
    TestPinnedIdentityDedupe();
    TestAppIdentity();
    TestSteamIdentityMerge(root);
    TestStagingStore(root);
    TestScreenshotIndex();
    TestClipboardIndex();
    TestMediaTimeline();
    TestMediaSnapshotPolicy();
    TestMediaSubscriptionPolicy();
    TestMediaSource();
    TestIdleHideDecision();
    TestMediaPresenceTransition();
    TestMarqueeStrip();
    TestMarqueeDpiPhaseContinuity();
    TestPersistence(root);
    TestIndexWriter();
    TestStoreGate(root);
    TestPersistenceFailure(root);
    TestScreenshotStoreReclaim(root);
    TestClipboardTextPolicy();
    TestClipboardHistoryLifecycle(root);
    TestClipboardHistoryProtectsUnreadableIndex(root);
    TestScreenshotStoreIndexLifecycle(root);
    TestStartupSmoke();
    TestLogRotationAndCrashDump(root);
    TestBoundedSessionCaches();
    TestMediaAsyncBudget();
    TestImmersiveFallbackSchedule();
    TestMenuLifetimeToken();
    TestThemeMenuTable();
    TestIslandLayout();
    TestIslandInteractions();
    TestIslandClickAway();
    TestIslandDismissSurfaceProperty();
    TestDockLayout();
    TestDockLayoutOverflow();
    TestDockModel(root);
    TestDockIndicator();
    TestEntranceTimeline();
    TestDropFilesBuffer();
    TestFileDropDataObject();
    TestStoredStreamMediumOwnership();
    TestClassifyDropResult();
    TestConfirmSourceMoved();
    TestClassifyRowDrag();
    TestFileDisplayName();
    TestClipboardRowText();
    TestDragGhostLayout();
    TestFileGrid();
    TestPreviewLayout();
    TestOverlayPlacement();
    TestCatalogEvents();
    TestGeometryAndMotion();
    TestLogoMotion();
    TestThemeTransition();
    TestReflectionTheme();
    TestPrismTheme();
    TestThemeSingleDesign();
    TestThemeTokenInitialization();
    TestThemeCatalog();
    TestIconRetryPolicy();
    TestPreferencesAppearance(root);
    TestMatteFallback();
    TestHighContrastTokens();
    const DisplayTestSummary display_summary = RunDisplayTests();
    g_checks += display_summary.checks;
    g_failures += display_summary.failures;
    const RuntimeTestSummary runtime_summary = RunRuntimeTests();
    g_checks += runtime_summary.checks;
    g_failures += runtime_summary.failures;
    const SignalTestSummary signal_summary = RunSignalTests();
    g_checks += signal_summary.checks;
    g_failures += signal_summary.failures;
    const ImmersiveTestSummary immersive_summary = RunImmersiveTests();
    g_checks += immersive_summary.checks;
    g_failures += immersive_summary.failures;
    const GovernanceTestSummary governance_summary = RunGovernanceTests();
    g_checks += governance_summary.checks;
    g_failures += governance_summary.failures;
    const PresenceTestSummary presence_summary = RunPresenceTests();
    g_checks += presence_summary.checks;
    g_failures += presence_summary.failures;
    const IslandStateTestSummary island_state_summary = RunIslandStateTests();
    g_checks += island_state_summary.checks;
    g_failures += island_state_summary.failures;
    const DockStateTestSummary dock_state_summary = RunDockStateTests();
    g_checks += dock_state_summary.checks;
    g_failures += dock_state_summary.failures;
    const SpectrumTestSummary spectrum_summary = RunSpectrumTests();
    g_checks += spectrum_summary.checks;
    g_failures += spectrum_summary.failures;
    RunP0PolicyTests(&g_checks, &g_failures);
    RunI18nTests(root, &g_checks, &g_failures);
    RunP3AcceptanceTests(root, &g_checks, &g_failures);
    std::error_code error;
    std::filesystem::remove_all(root, error);
    if (SUCCEEDED(ole)) {
        OleUninitialize();
    }
    std::cout << "checks=" << g_checks << " failures=" << g_failures << "\n";
    return g_failures == 0 ? 0 : 1;
}
