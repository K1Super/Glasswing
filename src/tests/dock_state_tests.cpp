// 任务栏视图状态测试：宿主动作队列、浮层仲裁与手势状态稳定性。
#include "ui/taskbar/dock/dock_state.h"
#include "ui/taskbar/preview/preview_layout.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>

using namespace gw;

struct DockStateTestSummary {
    int checks{0};
    int failures{0};
};

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::cout << "FAIL: " << message << "\n";
    }
}

void TestCommandQueue() {
    DockCommandQueue queue;
    int order = 0;
    int first = 0;
    int second = 0;
    queue.Post([&order, &first] {
        first = ++order;
    });
    queue.Post([&order, &second] {
        second = ++order;
    });
    Check(!queue.empty(), "入队后可结算");
    queue.Drain();
    Check(first == 1 && second == 2, "宿主动作按入队顺序结算");
    Check(queue.empty(), "结算后队列清空");

    int nested = 0;
    queue.Post([&queue, &nested] {
        queue.Post([&nested] { ++nested; });
    });
    queue.Drain();
    Check(nested == 0, "结算期间新入队的动作留到下一轮");
    queue.Drain();
    Check(nested == 1, "下一轮结算新动作");
}

void TestOverlayArbiter() {
    Check(ResolveDockOverlay(false, false, false) == DockOverlay::None, "无浮层");
    Check(ResolveDockOverlay(true, true, true) == DockOverlay::Menu, "菜单优先");
    Check(ResolveDockOverlay(false, true, true) == DockOverlay::Preview, "预览优先于提示");
    Check(ResolveDockOverlay(false, false, true) == DockOverlay::Tooltip, "仅提示");

    Check(DockOverlayAllows(DockOverlay::Preview, DockOverlay::None), "无浮层时可开预览");
    Check(DockOverlayAllows(DockOverlay::Tooltip, DockOverlay::None), "无浮层时可开提示");
    Check(DockOverlayAllows(DockOverlay::Menu, DockOverlay::Tooltip), "提示打开时菜单可替换");
    Check(DockOverlayAllows(DockOverlay::Menu, DockOverlay::Preview), "预览打开时菜单可替换");
    Check(!DockOverlayAllows(DockOverlay::Preview, DockOverlay::Menu), "菜单独占期间不开预览");
    Check(!DockOverlayAllows(DockOverlay::Tooltip, DockOverlay::Menu), "菜单独占期间不开提示");
    Check(!DockOverlayAllows(DockOverlay::Tooltip, DockOverlay::Preview), "预览期间不弹提示");
    Check(!DockOverlayAllows(DockOverlay::None, DockOverlay::None), "空请求不放行");

    // 同父层单子层不变量：任意两类浮层不会同时放行；
    // 仅菜单可替换预览/提示，预览可替换提示，反向一律拒绝
    for (const DockOverlay requested :
         {DockOverlay::Menu, DockOverlay::Preview, DockOverlay::Tooltip}) {
        for (const DockOverlay active :
             {DockOverlay::Menu, DockOverlay::Preview, DockOverlay::Tooltip}) {
            if (requested == active) {
                continue;
            }
            const bool expected =
                requested == DockOverlay::Menu ||
                (requested == DockOverlay::Preview && active == DockOverlay::Tooltip);
            Check(DockOverlayAllows(requested, active) == expected,
                  "同父层单子层仲裁矩阵");
        }
    }
}

void TestGesturePreservedAcrossModelChange() {
    DockDomains domains;
    domains.interaction.hover_model_ = 3;
    domains.interaction.hover_key_ = L"app";
    domains.interaction.pressed_ = true;
    domains.interaction.pressed_key_ = L"app";
    domains.interaction.dragging_ = true;
    domains.interaction.drag_key_ = L"app";
    domains.interaction.drag_insert_ = 2;
    DockModel next;
    next.pinned_count = 0;
    domains.model.model_ = next;
    Check(domains.interaction.hover_model_ == 3 && domains.interaction.hover_key_ == L"app",
          "模型替换不重建悬停手势");
    Check(domains.interaction.pressed_ && domains.interaction.pressed_key_ == L"app",
          "模型替换不重建按压手势");
    Check(domains.interaction.dragging_ && domains.interaction.drag_key_ == L"app",
          "模型替换不重建拖拽手势");
    Check(domains.interaction.drag_insert_ == 2, "模型替换保留拖拽插入位");
    Check(domains.model.model_.apps.empty() && domains.model.model_.pinned_count == 0,
          "模型替换只写模型域");
}

void TestModelChangeLayering() {
    DockModel previous;
    previous.pinned_count = 1;
    previous.running_count = 0;
    DockApp pinned;
    pinned.key = L"app";
    pinned.name = L"App";
    pinned.pinned = true;
    pinned.pinned_index = 0;
    previous.apps.push_back(pinned);
    Check(ClassifyDockModelChange(previous, previous) == DockModelChange::None, "相同模型无变化");

    DockModel renamed = previous;
    renamed.apps[0].name = L"App 新标题";
    Check(ClassifyDockModelChange(previous, renamed) == DockModelChange::ContentOnly,
          "标题变化只算内容变化");

    // 图标就绪属于真实内容变化：一旦被判成无变化，新模型会被丢弃，
    // 缺图标时的兜底字母就会永久停留在界面上。
    DockModel icon_ready = previous;
    icon_ready.apps[0].icon =
        MakeImageRef(2, 2, std::vector<std::uint8_t>(16, static_cast<std::uint8_t>(0xFF)));
    Check(ClassifyDockModelChange(previous, icon_ready) == DockModelChange::ContentOnly,
          "图标就绪只算内容变化");
    DockModel icon_replaced = icon_ready;
    icon_replaced.apps[0].icon =
        MakeImageRef(2, 2, std::vector<std::uint8_t>(16, static_cast<std::uint8_t>(0x7F)));
    Check(ClassifyDockModelChange(icon_ready, icon_replaced) == DockModelChange::ContentOnly,
          "图标替换同样只算内容变化");

    DockModel activated = previous;
    activated.apps[0].active = true;
    Check(ClassifyDockModelChange(previous, activated) == DockModelChange::ContentOnly,
          "前台激活只算内容变化");

    DockModel with_window = previous;
    RunningWindow window;
    window.hwnd = reinterpret_cast<HWND>(static_cast<INT_PTR>(0x9));
    window.title = L"窗口";
    with_window.apps[0].windows.push_back(window);
    Check(ClassifyDockModelChange(previous, with_window) == DockModelChange::ContentOnly,
          "窗口集合变化只算内容变化");

    DockModel running = previous;
    running.apps[0].running = true;
    running.running_count = 1;
    Check(ClassifyDockModelChange(previous, running) == DockModelChange::Structural,
          "运行数量变化重建布局");

    DockModel reordered = previous;
    DockApp second;
    second.key = L"other";
    second.name = L"Other";
    reordered.apps.insert(reordered.apps.begin(), second);
    Check(ClassifyDockModelChange(previous, reordered) == DockModelChange::Structural,
          "新增应用重建布局");

    DockModel pinned_moved = previous;
    pinned_moved.apps[0].pinned_index = 2;
    Check(ClassifyDockModelChange(previous, pinned_moved) == DockModelChange::Structural,
          "固定顺序变化重建布局");
}

void TestPreviewFirstFrameRatio() {
    const std::vector<SIZE> sources{{1920, 1080}, {1024, 768}, {800, 600}};
    const PreviewLayout layout = ComputePreviewLayout(sources, 0, 1600.0f);
    Check(layout.cards.size() == sources.size(), "每个窗口一张预览卡片");
    for (size_t i = 0; i < layout.cards.size(); ++i) {
        const SIZE thumb = PreviewThumbSize(sources[i]);
        const RectF& well = layout.cards[i].well;
        const float well_ratio = well.width() / well.height();
        const float thumb_ratio = static_cast<float>(thumb.cx) / static_cast<float>(thumb.cy);
        Check(std::abs(well_ratio - thumb_ratio) < 0.02f, "首帧卡片画面区保持真实源比例");
    }
}

void TestPreviewIndexRemap() {
    std::vector<PreviewWindowEntry> order{{reinterpret_cast<HWND>(1), L"a"},
                                          {reinterpret_cast<HWND>(2), L"b"}};
    const std::vector<PreviewWindowEntry> incoming{{reinterpret_cast<HWND>(2), L"b"},
                                                   {reinterpret_cast<HWND>(1), L"a"}};
    ReconcilePreviewWindows(order, incoming);
    Check(order.size() == 2 && order[0].hwnd == reinterpret_cast<HWND>(1),
          "预览下标按窗口身份保留既有顺序");
    const std::vector<PreviewWindowEntry> replaced{{reinterpret_cast<HWND>(3), L"c"}};
    ReconcilePreviewWindows(order, replaced);
    Check(order.size() == 1 && order[0].hwnd == reinterpret_cast<HWND>(3),
          "集合被替换后只保留仍在的窗口");
}

}  // namespace

void TestDockMenuWindowLimit() {
    // 菜单条目与激活动作共用同一截断函数：边界必须单调且不超过登记上限
    Check(DockMenuWindowCount(0) == 0, "无窗口时不生成菜单窗口项");
    Check(DockMenuWindowCount(1) == 1, "单窗口保留原数量");
    Check(DockMenuWindowCount(kDockMenuWindowLimit) == kDockMenuWindowLimit,
          "恰好达到上限时全部保留");
    Check(DockMenuWindowCount(kDockMenuWindowLimit + 1) == kDockMenuWindowLimit,
          "超过上限时截断到登记上限");
    Check(DockMenuWindowCount(1000) == kDockMenuWindowLimit, "大量窗口统一截断");
}

DockStateTestSummary RunDockStateTests() {
    TestCommandQueue();
    TestOverlayArbiter();
    TestDockMenuWindowLimit();
    TestGesturePreservedAcrossModelChange();
    TestModelChangeLayering();
    TestPreviewFirstFrameRatio();
    TestPreviewIndexRemap();
    DockStateTestSummary summary;
    summary.checks = g_checks;
    summary.failures = g_failures;
    return summary;
}
