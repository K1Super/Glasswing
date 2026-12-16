#include "platform/icon_cache.h"
#include "platform/app_identity.h"
#include "platform/backdrop_stats.h"
#include "platform/catalog_events.h"
#include "platform/clipboard_index.h"
#include "platform/media_timeline.h"
#include "platform/persistence.h"
#include "platform/pinned_store.h"
#include "platform/preferences.h"
#include "platform/screenshot_index.h"
#include "platform/staging_store.h"
#include "platform/store_format.h"
#include "platform/window_catalog.h"
#include "ui/core/geometry.h"
#include "ui/core/contrast.h"
#include "ui/core/entrance_timeline.h"
#include "ui/core/logo_motion.h"
#include "ui/core/motion.h"
#include "ui/core/theme.h"
#include "ui/core/theme_transition.h"
#include "ui/island/island_layout.h"
#include "ui/taskbar/dock_indicator.h"
#include "ui/taskbar/dock_layout.h"
#include "ui/taskbar/dock_model.h"
#include "ui/taskbar/preview_layout.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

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
    const auto root = std::filesystem::temp_directory_path() /
                      (L"GlasswingTests-" + std::to_wstring(GetCurrentProcessId()));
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
    Check(empty.status == gw::store::ReadStatus::Malformed, "空文件判定为格式损坏");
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
    Check(store.Add(L"C:\\Data\\report.pdf"), "新增暂存文件");
    Check(!store.Add(L"c:\\data\\REPORT.pdf"), "大小写不同视为同一文件");
    Check(store.Add(L"D:\\图片\\雨.png"), "新增中文路径");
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
        gw::IslandState::Expanded, gw::IslandTab::Media, expanded.width, expanded.height, 3, 2,
        4);
    Check(media.play.width() > 0.0f && media.progress_track.width() > 0.0f, "媒体控件布局有效");
    const gw::IslandLayout clipboard = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Clipboard, expanded.width, expanded.height, 3,
        2, 4);
    Check(clipboard.visible_rows >= 3, "剪贴板至少可见三行");
    Check(clipboard.clear_button.width() > 0.0f, "非空剪贴板显示清空按钮");
    Check(clipboard.clear_button.top >= clipboard.segmented.bottom,
          "清空按钮与分段控件不重叠");
    const gw::IslandLayout screenshots = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Screenshots, expanded.width,
        expanded.height, 3, 2, 4);
    Check(screenshots.visible_rows >= 3, "截图至少可见三行");
    Check(screenshots.clear_button.width() > 0.0f, "非空截图页显示清空按钮");
    Check(screenshots.tab[3].right <= screenshots.content.right - 14.0f + 0.01f,
          "四枚页签全部位于内容区内");
    for (int i = 1; i < gw::kIslandTabCount; ++i) {
        Check(screenshots.tab[i].left > screenshots.tab[i - 1].right,
              "页签之间保持间隙且顺序递增");
    }
    const gw::RectF preview_image = gw::ScreenshotPreviewImageRect(screenshots);
    const gw::RectF preview_meta = gw::ScreenshotPreviewMetaRect(screenshots);
    const gw::RectF preview_copy = gw::ScreenshotPreviewActionRect(screenshots, 0);
    const gw::RectF preview_open = gw::ScreenshotPreviewActionRect(screenshots, 1);
    const gw::RectF preview_reveal = gw::ScreenshotPreviewActionRect(screenshots, 2);
    const gw::RectF preview_remove = gw::ScreenshotPreviewActionRect(screenshots, 3);
    Check(preview_image.bottom <= preview_meta.top, "预览图与元信息不重叠");
    Check(preview_meta.bottom <= preview_copy.top, "元信息与动作按钮不重叠");
    Check(preview_copy.right <= preview_open.left &&
              preview_open.right <= preview_reveal.left &&
              preview_reveal.right <= preview_remove.left,
          "预览动作按钮互不重叠");
    Check(preview_remove.right <= screenshots.list.right + 0.01f, "预览动作不越出列表区");
    const gw::IslandLayout files = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Files, expanded.width, expanded.height, 0, 0,
        0);
    Check(files.drop_zone.width() > 0.0f, "空暂存显示拖放区");
    Check(media.previous.right < media.play.left && media.next.left > media.play.right,
          "媒体控制按钮互不重叠");

    const gw::RectF row = gw::ListRowRect(clipboard, 1, 10.0f);
    CheckNear(row.top, clipboard.list.top + (clipboard.row_height + 4.0f) - 10.0f, 0.01f,
              "列表行滚动偏移");

    Check(gw::FormatDuration(65.0) == L"1:05", "时长格式化");
    Check(gw::FormatDuration(0.0) == L"0:00", "零时长格式化");
    Check(gw::FormatDuration(-3.0) == L"0:00", "负时长归零");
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
        gw::IslandState::Expanded, gw::IslandTab::Media, expanded.width, expanded.height, 3, 3,
        3);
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

    input.tab = gw::IslandTab::Clipboard;
    const gw::IslandLayout clipboard = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Clipboard, expanded.width, expanded.height, 3,
        3, 3);
    input.x = (clipboard.clear_button.left + clipboard.clear_button.right) * 0.5f;
    input.y = (clipboard.clear_button.top + clipboard.clear_button.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::Clear, "清空按钮命中");

    const gw::RectF row0 = gw::ListRowRect(clipboard, 0, 0.0f);
    input.x = row0.left + 20.0f;
    input.y = (row0.top + row0.bottom) * 0.5f;
    hit = gw::HitTestIsland(input);
    Check(hit.kind == Kind::ClipboardRow && hit.index == 0, "剪贴板行命中");

    const gw::RectF row1 = gw::ListRowRect(clipboard, 1, 0.0f);
    input.y = (row1.top + row1.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).index == 1, "第二行索引正确");

    // 行内移除：只在悬停行上暴露，且与复制按钮互不重叠
    input.hover_row = 0;
    const gw::RectF clip_remove = gw::ClipboardRemoveRect(row0);
    input.x = (clip_remove.left + clip_remove.right) * 0.5f;
    input.y = (clip_remove.top + clip_remove.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::ClipboardRemove, "剪贴板行移除命中");
    const gw::RectF clip_copy = gw::ClipboardCopyRect(row0);
    input.x = (clip_copy.left + clip_copy.right) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::ClipboardRow, "复制按钮仍是复制动作");
    input.hover_row = 1;
    input.x = (clip_remove.left + clip_remove.right) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::ClipboardRow, "未悬停行不暴露移除操作");
    input.hover_row = -1;

    input.y = row0.bottom + 2.0f;
    Check(gw::HitTestIsland(input).kind == Kind::ListSurface, "行间隙归属列表空白");

    input.y = clipboard.list.top - 12.0f;
    input.x = clipboard.list.left + 20.0f;
    Check(gw::HitTestIsland(input).kind == Kind::Blank, "标题空白区关闭面板");

    input.tab = gw::IslandTab::Screenshots;
    input.scroll = 0.0f;
    const gw::IslandLayout screenshots = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Screenshots, expanded.width,
        expanded.height, 3, 3, 3);
    const gw::RectF shot_row = gw::ListRowRect(screenshots, 0, 0.0f);
    input.x = shot_row.left + 20.0f;
    input.y = (shot_row.top + shot_row.bottom) * 0.5f;
    hit = gw::HitTestIsland(input);
    Check(hit.kind == Kind::ScreenshotRow && hit.index == 0, "截图行命中");
    input.hover_row = 0;
    const gw::RectF shot_copy = gw::ClipboardCopyRect(shot_row);
    input.x = (shot_copy.left + shot_copy.right) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::ScreenshotCopy, "截图行复制命中");
    const gw::RectF shot_remove = gw::ClipboardRemoveRect(shot_row);
    input.x = (shot_remove.left + shot_remove.right) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::ScreenshotRemove, "截图行删除命中");
    input.hover_row = -1;

    input.screenshot_open = true;
    const gw::RectF preview_copy = gw::ScreenshotPreviewActionRect(screenshots, 0);
    input.x = (preview_copy.left + preview_copy.right) * 0.5f;
    input.y = (preview_copy.top + preview_copy.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::ScreenshotPreviewCopy, "预览复制命中");
    const gw::RectF preview_reveal = gw::ScreenshotPreviewActionRect(screenshots, 2);
    input.x = (preview_reveal.left + preview_reveal.right) * 0.5f;
    input.y = (preview_reveal.top + preview_reveal.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::ScreenshotPreviewReveal,
          "预览打开所在文件夹命中");
    const gw::RectF preview_remove = gw::ScreenshotPreviewActionRect(screenshots, 3);
    input.x = (preview_remove.left + preview_remove.right) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::ScreenshotPreviewRemove, "预览删除命中");
    input.x = (screenshots.list.left + screenshots.list.right) * 0.5f;
    input.y = (screenshots.list.top + screenshots.list.bottom) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::ScreenshotPreview, "预览空白区返回");
    input.screenshot_open = false;

    input.tab = gw::IslandTab::Files;
    const gw::IslandLayout files = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Files, expanded.width, expanded.height, 3, 3,
        3);
    const gw::RectF file_row = gw::ListRowRect(files, 1, 0.0f);    input.hover_row = 1;
    const gw::RectF show = gw::FileShowRect(file_row);
    input.x = (show.left + show.right) * 0.5f;
    input.y = (show.top + show.bottom) * 0.5f;
    hit = gw::HitTestIsland(input);
    Check(hit.kind == Kind::FileShow && hit.index == 1, "悬停行显示操作");

    const gw::RectF remove = gw::FileRemoveRect(file_row);
    input.x = (remove.left + remove.right) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::FileRemove, "移除操作命中");

    input.x = (show.right + remove.left) * 0.5f;
    Check(gw::HitTestIsland(input).kind == Kind::FileRow, "操作按钮间隙不误触");

    input.hover_row = 0;
    Check(gw::HitTestIsland(input).kind == Kind::FileRow, "未悬停行不暴露行操作");

    const gw::IslandLayout empty_files = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Files, expanded.width, expanded.height, 0, 0,
        0);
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

void TestDockModel() {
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
            gw::ResolveTheme(gw::ThemeKind::Glass, tone, gw::SurfaceRole::Dock,
                             gw::SceneSample{}, tone);
        Check(dock.surface.glass.a > 0.0f && dock.surface.glass.a < 0.01f,
              "光感任务栏保持近乎全透");
        Check(dock.surface.glass.r == dock.surface.glass.g &&
                  dock.surface.glass.g == dock.surface.glass.b,
              "光感玻璃必须无色中性");
        Check(dock.surface.border.a > 0.1f, "光感边缘必须可见");
        Check(dock.surface.specular.a > 0.05f, "光感顶部受光必须存在");
        Check(Luminance(dock.ink.primary) > 0.8f, "光感文字保持冷白层级");
        Check(dock.interaction.hover.a < dock.interaction.selected.a &&
                  dock.interaction.selected.a < dock.interaction.pressed.a,
              "悬停、选中与按压反馈逐级增强");

        const gw::ThemeTokens island =
            gw::ResolveTheme(gw::ThemeKind::Glass, tone, gw::SurfaceRole::IslandCapsule,
                             gw::SceneSample{}, tone);
        Check(island.island.surface.a > 0.2f && island.island.surface.a < 0.5f,
              "光感灵动岛表面必须可辨识");
        Check(island.island.surface.r == island.island.surface.g &&
                  island.island.surface.g == island.island.surface.b,
              "光感灵动岛表面必须中性");

        const gw::ThemeTokens menu =
            gw::ResolveTheme(gw::ThemeKind::Glass, tone, gw::SurfaceRole::Menu,
                             gw::SceneSample{}, tone);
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
              gw::SurfaceRole::IslandPanel, gw::SurfaceRole::Menu,
              gw::SurfaceRole::Tooltip, gw::SurfaceRole::Preview}) {
            const gw::ThemeTokens tokens =
                gw::ResolveTheme(gw::ThemeKind::Frost, tone, role, gw::SceneSample{}, tone);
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

void TestAdaptiveGovernor() {
    for (const float center : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
        for (const float spread : {0.0f, 0.2f, 0.5f}) {
            gw::SceneSample sample;
            sample.p10 = std::max(0.0f, center - spread * 0.5f);
            sample.p50 = center;
            sample.p90 = std::min(1.0f, center + spread * 0.5f);
            sample.spread = sample.p90 - sample.p10;
            sample.valid = true;
            for (const gw::SurfaceRole role :
                 {gw::SurfaceRole::Dock, gw::SurfaceRole::IslandCapsule,
                  gw::SurfaceRole::IslandPanel}) {
                const gw::ThemeTokens tokens = gw::ResolveTheme(
                    gw::ThemeKind::Adaptive, gw::Tone::Dark, role, sample, gw::Tone::Dark);
                const float background = tokens.surface.luminance;
                Check(gw::contrast::ContrastRatio(Luminance(tokens.ink.primary), background) >=
                          4.5f,
                      "自适应主文字必须达标");
                Check(gw::contrast::ContrastRatio(Luminance(tokens.ink.secondary),
                                                  background) >= 4.5f,
                      "自适应副文字必须达标");
                Check(gw::contrast::ContrastRatio(Luminance(tokens.ink.tertiary),
                                                  background) >= 3.2f,
                      "自适应三级文字必须达标");
                Check(gw::contrast::ContrastRatio(Luminance(tokens.ink.danger), background) >=
                          3.0f,
                      "自适应危险色必须达标");
                Check(gw::contrast::ContrastRatio(Luminance(tokens.ink.success), background) >=
                          3.0f,
                      "自适应成功色必须达标");
                Check(tokens.surface.glass.a <= 0.53f, "自适应遮盖不得超过角色上限");
            }
        }
    }
}

void TestToneHysteresis() {
    gw::SceneSample bright;
    bright.p10 = 0.9f;
    bright.p50 = 0.95f;
    bright.p90 = 1.0f;
    bright.spread = 0.1f;
    bright.valid = true;
    const gw::ThemeTokens forced_dark = gw::ResolveTheme(
        gw::ThemeKind::Adaptive, gw::Tone::Light, gw::SurfaceRole::Dock, bright,
        gw::Tone::Light);
    Check(forced_dark.tone == gw::Tone::Dark, "亮背景即使偏好浅色也必须改判深墨");

    gw::SceneSample dark;
    dark.p10 = 0.0f;
    dark.p50 = 0.05f;
    dark.p90 = 0.1f;
    dark.spread = 0.1f;
    dark.valid = true;
    const gw::ThemeTokens forced_light = gw::ResolveTheme(
        gw::ThemeKind::Adaptive, gw::Tone::Dark, gw::SurfaceRole::Dock, dark,
        gw::Tone::Dark);
    Check(forced_light.tone == gw::Tone::Light, "暗背景即使偏好深墨也必须改判浅墨");

    const gw::ThemeTokens again = gw::ResolveTheme(
        gw::ThemeKind::Adaptive, gw::Tone::Dark, gw::SurfaceRole::Dock, bright,
        forced_dark.tone);
    Check(again.tone == forced_dark.tone, "连续解析必须稳定在同一色调");
}

void TestMatteFallback() {
    const gw::ThemeTokens frost =
        gw::ResolveTheme(gw::ThemeKind::Frost, gw::Tone::Dark, gw::SurfaceRole::Dock,
                         gw::SceneSample{}, gw::Tone::Dark);
    const gw::ThemeTokens matte = gw::MatteFallback(frost);
    Check(!matte.surface.blur, "哑光回退必须关闭模糊开关");
    CheckNear(matte.surface.glass.a, frost.surface.glass.a + 0.04f, 0.001f,
              "哑光回退必须提高材质密度");
    CheckNear(matte.surface.grain_alpha, frost.surface.grain_alpha + 0.008f, 0.001f,
              "哑光回退必须略增颗粒");
}

void TestSceneSampleFresh() {
    gw::SceneSample sample;
    sample.valid = true;
    sample.stamp_ms = 1000;
    Check(gw::SceneSampleFresh(sample, 5000, 15000), "时限内的样本必须有效");
    Check(!gw::SceneSampleFresh(sample, 20000, 15000), "超过时限的样本必须失效");
    sample.valid = false;
    Check(!gw::SceneSampleFresh(sample, 5000, 15000), "无效样本不得通过新鲜度检查");
    sample.valid = true;
    sample.stamp_ms = 0;
    Check(!gw::SceneSampleFresh(sample, 5000, 15000), "缺少时间戳的样本必须失效");
}

void TestThemeTransition() {
    const gw::ThemeTokens glass =
        gw::ResolveTheme(gw::ThemeKind::Glass, gw::Tone::Dark, gw::SurfaceRole::Menu,
                         gw::SceneSample{}, gw::Tone::Dark);
    const gw::ThemeTokens frost =
        gw::ResolveTheme(gw::ThemeKind::Frost, gw::Tone::Dark, gw::SurfaceRole::Menu,
                         gw::SceneSample{}, gw::Tone::Dark);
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
        Check(preferences.appearance == L"adaptive", "非法主题值必须回退默认");
    }
}

void TestBackdropStats() {
    constexpr int kSize = 32;
    std::vector<std::uint8_t> white(static_cast<size_t>(kSize) * kSize * 4, 0xFF);
    const auto white_stats = gw::ComputeLuminanceStats(white.data(), kSize, kSize, kSize * 4, 4,
                                                       false, {}, 1);
    Check(white_stats.valid, "纯白缓冲统计有效");
    CheckNear(white_stats.p10, 1.0f, 0.01f, "纯白 p10");
    CheckNear(white_stats.p90, 1.0f, 0.01f, "纯白 p90");

    std::vector<std::uint8_t> split(static_cast<size_t>(kSize) * kSize * 4, 0xFF);
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize / 2; ++x) {
            std::uint8_t* pixel = split.data() + (static_cast<size_t>(y) * kSize + x) * 4;
            pixel[0] = 0;
            pixel[1] = 0;
            pixel[2] = 0;
        }
    }
    const auto split_stats = gw::ComputeLuminanceStats(split.data(), kSize, kSize, kSize * 4,
                                                       4, false, {}, 1);
    CheckNear(split_stats.p10, 0.0f, 0.01f, "半黑半白 p10 为黑");
    CheckNear(split_stats.p90, 1.0f, 0.01f, "半黑半白 p90 为白");
    CheckNear(split_stats.spread, 1.0f, 0.02f, "半黑半白离散度接近 1");

    const std::vector<gw::PixelRect> excluded = {
        gw::PixelRect{0, 0, kSize, kSize}};
    const auto excluded_stats = gw::ComputeLuminanceStats(
        split.data(), kSize, kSize, kSize * 4, 4, false, excluded, 1);
    Check(!excluded_stats.valid, "全部剔除后必须返回无效样本");

    std::vector<std::uint8_t> fp16(static_cast<size_t>(kSize) * kSize * 8, 0);
    for (size_t index = 0; index < static_cast<size_t>(kSize) * kSize; ++index) {
        std::uint16_t* pixel = reinterpret_cast<std::uint16_t*>(
            fp16.data() + index * 8);
        pixel[0] = 0x3C00;  // 1.0
        pixel[1] = 0x3C00;
        pixel[2] = 0x3C00;
        pixel[3] = 0x3C00;
    }
    const auto fp16_stats = gw::ComputeLuminanceStats(fp16.data(), kSize, kSize, kSize * 8,
                                                      8, true, {}, 1);
    Check(fp16_stats.valid, "FP16 缓冲统计有效");
    CheckNear(fp16_stats.p50, 1.0f, 0.01f, "FP16 纯白亮度正确");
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
}

}  // namespace

int main() {
    std::cout << "Glasswing tests\n";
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
    TestPersistence(root);
    TestIslandLayout();
    TestIslandInteractions();
    TestDockLayout();
    TestDockLayoutOverflow();
    TestDockModel();
    TestDockIndicator();
    TestEntranceTimeline();
    TestPreviewLayout();
    TestCatalogEvents();
    TestGeometryAndMotion();
    TestLogoMotion();
    TestThemeTransition();
    TestPreferencesAppearance(root);
    TestBackdropStats();
    TestMatteFallback();
    TestSceneSampleFresh();
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::cout << "checks=" << g_checks << " failures=" << g_failures << "\n";
    return g_failures == 0 ? 0 : 1;
}
