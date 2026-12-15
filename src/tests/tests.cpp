#include "platform/icon_cache.h"
#include "platform/app_identity.h"
#include "platform/pinned_store.h"
#include "platform/staging_store.h"
#include "platform/store_format.h"
#include "platform/window_catalog.h"
#include "ui/core/geometry.h"
#include "ui/core/logo_motion.h"
#include "ui/core/motion.h"
#include "ui/core/theme.h"
#include "ui/island/island_layout.h"
#include "ui/taskbar/dock_layout.h"
#include "ui/taskbar/dock_model.h"

#include <windows.h>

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
    Check(read == lines, "行式存储读取一致");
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
    Check(loaded.Load(path), "固定项加载成功");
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
    Check(!gw::SameAppIdentity(L"Chat.App", L"D:\\Software\\Chat\\Chat.exe", L"Mail.App",
                               L"D:\\Software\\Chat\\Chat.exe"),
          "不同 AUMID 不按宿主 exe 合并");
    Check(gw::SameAppIdentity(L"", L"D:\\Software\\Chat\\Chat.exe", L"Chat.App",
                              L"D:\\Software\\Chat\\Chat.exe"),
          "一侧缺 AUMID 时按可执行文件身份合并");
    Check(!gw::SameAppIdentity(L"", L"D:\\Software\\Chat\\Chat.exe", L"", L""),
          "缺少身份证据不合并");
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
    Check(loaded.Load(path), "暂存加载成功");
    Check(loaded.items() == store.items(), "暂存往返一致");
    Check(loaded.Remove(L"D:\\图片\\雨.png"), "移除暂存文件");
    Check(loaded.items().size() == 1, "移除后数量正确");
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
        gw::IslandState::Expanded, gw::IslandTab::Media, expanded.width, expanded.height, 3, 2);
    Check(media.play.width() > 0.0f && media.progress_track.width() > 0.0f, "媒体控件布局有效");
    const gw::IslandLayout clipboard = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Clipboard, expanded.width, expanded.height, 3,
        2);
    Check(clipboard.visible_rows >= 3, "剪贴板至少可见三行");
    Check(clipboard.clear_button.width() > 0.0f, "非空剪贴板显示清空按钮");
    Check(clipboard.clear_button.top >= clipboard.segmented.bottom,
          "清空按钮与分段控件不重叠");
    const gw::IslandLayout files = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Files, expanded.width, expanded.height, 0, 0);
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
    input.media_can_previous = false;
    input.media_can_next = false;
    input.media_can_seek = false;
    const gw::IslandLayout media = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Media, expanded.width, expanded.height, 3, 3);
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
        3);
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

    input.y = row0.bottom + 2.0f;
    Check(gw::HitTestIsland(input).kind == Kind::ListSurface, "行间隙归属列表空白");

    input.y = clipboard.list.top - 12.0f;
    Check(gw::HitTestIsland(input).kind == Kind::Blank, "标题空白区关闭面板");

    input.tab = gw::IslandTab::Files;
    const gw::IslandLayout files = gw::ComputeLayout(
        gw::IslandState::Expanded, gw::IslandTab::Files, expanded.width, expanded.height, 3, 3);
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
        gw::IslandState::Expanded, gw::IslandTab::Files, expanded.width, expanded.height, 0, 0);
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
    return 0.2126f * color.r + 0.7152f * color.g + 0.0722f * color.b;
}

void TestThemeMaterial() {
    for (const gw::Theme theme : {gw::Theme::Dark, gw::Theme::Light}) {
        const gw::Palette palette = gw::MakePalette(theme);
        Check(palette.glass.a > 0.0f && palette.glass.a < 0.01f,
              "任务栏与灵动岛透明玻璃不得铺底色");
        Check(palette.glass.a < palette.glass_overlay.a,
              "内容密度高的浮层必须比主界面更实以保持可读");
        Check(palette.glass.r == palette.glass.g && palette.glass.g == palette.glass.b,
              "主界面玻璃必须是无色中性灰");
        Check(palette.glass_overlay.r == palette.glass_overlay.g &&
                  palette.glass_overlay.g == palette.glass_overlay.b,
              "浮层玻璃必须是无色中性灰");
        Check(palette.glass_border.a > 0.1f, "玻璃边缘必须可见");
        Check(palette.glass_top_hairline.a > 0.05f, "顶部受光发丝线必须存在");
        Check(Luminance(palette.text_primary) > 0.8f,
              "玻璃文字必须保持冷白高对比");
        Check(palette.hover.a < palette.selected.a &&
                  palette.selected.a < palette.pressed.a,
              "悬停、选中与按压反馈必须逐级增强");

        const gw::IslandPalette island = gw::MakeIslandPalette(theme);
        Check(island.surface.a > 0.2f && island.surface.a < 0.5f,
              "灵动岛表面必须在任意应用窗口之上可辨识");
        Check(island.surface.r == island.surface.g &&
                  island.surface.g == island.surface.b,
              "灵动岛表面必须是无色中性灰");
        Check(island.glass.a == palette.glass.a &&
                  island.border.a == palette.glass_border.a,
              "灵动岛与任务栏必须共用同一玻璃材质");
        Check(island.fill.a == palette.hover.a &&
                  island.fill_strong.a == palette.selected.a,
              "灵动岛交互底色必须与任务栏同源");
        Check(Luminance(island.text_primary) > 0.8f,
              "灵动岛文字必须与任务栏保持同一冷白层级");
    }
}

}  // namespace

int main() {
    std::cout << "Glasswing tests\n";
    const auto root = TempRoot();
    TestStoreFormat(root);
    TestPinnedStore(root);
    TestPinnedIdentityDedupe();
    TestAppIdentity();
    TestStagingStore(root);
    TestIslandLayout();
    TestIslandInteractions();
    TestDockLayout();
    TestDockLayoutOverflow();
    TestDockModel();
    TestGeometryAndMotion();
    TestLogoMotion();
    TestThemeMaterial();
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::cout << "checks=" << g_checks << " failures=" << g_failures << "\n";
    return g_failures == 0 ? 0 : 1;
}
