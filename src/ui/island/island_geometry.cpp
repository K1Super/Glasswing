// 灵动岛几何职责：几何应用、布局查询、滚动钳制与表面容量包络。
#include "ui/island/island_geometry.h"
#include "ui/island/island_window.h"

#include "platform/desktop/shell_environment.h"

#include <shellapi.h>

#include <algorithm>
#include <cmath>

namespace gw {

void IslandGeometry::DesiredSurfaceCapacity(int required_width,
                                          int required_height,
                                          int* capacity_width,
                                          int* capacity_height) const {
    // 三态形变都会逐帧增大窗口，容量按最大状态包络一次分配，避免动画期重建表面
    const IslandMetrics envelope = IslandSurfaceEnvelope();
    const float scale = static_cast<float>(owner_.dpi_ > 0 ? owner_.dpi_ : 96) / 96.0f;
    const float width_dip = envelope.width + metric::kWindowPad * 2.0f;
    const float height_dip = envelope.height + metric::kWindowPad * 2.0f;
    const int budget_width =
        std::max(1, static_cast<int>(std::lround(width_dip * scale)));
    const int budget_height =
        std::max(1, static_cast<int>(std::lround(height_dip * scale)));
    *capacity_width = std::max(required_width, budget_width);
    *capacity_height = std::max(required_height, budget_height);
}

void IslandGeometry::ApplyEnvironmentGeometry() {
    if (!owner_.state_machine_.IsSurfaceActive() || owner_.morphing_) {
        return;
    }
    owner_.geometry_.ApplyGeometry();
}

void IslandGeometry::ApplyGeometry() {
    // 只读外壳环境快照：缓存最多 5 秒刷新一次，动画帧内不再发起任何跨进程查询
    const ShellEnvironment& env = owner_.environment_.Get();
    const RECT bounds = env.monitor_bounds;
    int top_inset = 0;
    if (env.taskbar.enabled && env.taskbar.thickness > 0 && env.taskbar.edge == ABE_TOP) {
        top_inset = env.taskbar.thickness;
    }
    const unsigned previous_dpi = owner_.dpi_;
    const unsigned monitor_dpi = env.dpi;
    owner_.SetMonitorDpi(monitor_dpi);
    if (monitor_dpi != previous_dpi) {
        // 异步环境快照更新 DPI 后，文件图标按新分辨率重新请求，避免沿用旧尺寸位图
        owner_.requested_icons_.clear();
        if (owner_.state_ == IslandState::Expanded && owner_.tab_ == IslandTab::Files) {
            owner_.content_controller_.RequestFileIcons();
        }
    }
    const float scale = static_cast<float>(monitor_dpi) / 96.0f;
    const int width_px = std::max(1, static_cast<int>(std::lround(
                                        (owner_.metrics_.width + metric::kWindowPad * 2.0f) * scale)));
    const int height_px = std::max(1, static_cast<int>(std::lround(
                                         (owner_.metrics_.height + metric::kWindowPad * 2.0f) * scale)));
    const int x = bounds.left + (bounds.right - bounds.left - width_px) / 2;
    const int base_y = bounds.top + top_inset +
                       static_cast<int>(std::lround(metric::kIslandTop * scale));
    // 自动隐藏：按同一进度把窗口上移，最终只把顶端一条玻璃边缘留在屏幕内
    const int strip_px =
        std::max(1, static_cast<int>(std::lround(island_timing::kDockStripDip * scale)));
    const int hidden_shift = static_cast<int>(std::lround(
        owner_.dock_hidden_ * static_cast<float>(base_y - bounds.top + height_px - strip_px)));
    const int y = base_y - hidden_shift;
    owner_.SetGlassFrameInset(metric::kWindowPad, owner_.metrics_.radius, x, y, width_px, height_px);
}

IslandLayout IslandGeometry::CurrentLayout() const {
    return ComputeLayout(owner_.state_, owner_.tab_, owner_.metrics_.width, owner_.metrics_.height,
                         static_cast<int>(owner_.staging_.items().size()));
}

float* IslandGeometry::ScrollValue(IslandTab tab) {
    return &owner_.scroll_[static_cast<int>(tab)];
}

float* IslandGeometry::ScrollTarget(IslandTab tab) {
    return &owner_.scroll_target_[static_cast<int>(tab)];
}

float IslandGeometry::MaxScrollFor(IslandTab tab) const {
    const IslandMetrics expanded = MetricsFor(IslandState::Expanded);
    const IslandLayout layout = ComputeLayout(
        IslandState::Expanded, tab, expanded.width, expanded.height,
        static_cast<int>(owner_.staging_.items().size()));
    return MaxScrollOffset(ContentRowCount(layout, owner_.content_controller_.ItemCountFor(tab)), layout.row_height,
                           layout.row_gap, layout.list.height());
}

float IslandGeometry::GridScrollStep(IslandTab tab) const {
    const IslandMetrics expanded = MetricsFor(IslandState::Expanded);
    const IslandLayout layout = ComputeLayout(
        IslandState::Expanded, tab, expanded.width, expanded.height,
        static_cast<int>(owner_.staging_.items().size()));
    return layout.columns > 0 ? layout.row_height + layout.row_gap : 0.0f;
}

int IslandGeometry::FileIconPixelSize() const {
    // 请求分辨率跟随显示器 DPI：48dip 在 150% 缩放下需要 72px 源图，
    // 直接放大 48px 位图会让整页图标发虚
    const int size = static_cast<int>(std::lround(48.0 * static_cast<double>(owner_.dpi_) / 96.0));
    return std::max(16, size);
}

void IslandGeometry::ClampScrolls() {
    for (int i = 0; i < kIslandTabCount; ++i) {
        const IslandTab tab = static_cast<IslandTab>(i);
        const float max_scroll = owner_.geometry_.MaxScrollFor(tab);
        owner_.scroll_[i] = std::clamp(owner_.scroll_[i], 0.0f, max_scroll);
        owner_.scroll_target_[i] = std::clamp(owner_.scroll_target_[i], 0.0f, max_scroll);
    }
}

void IslandGeometry::OnDpiChanged(unsigned dpi) {
    owner_.environment_.SetDpiHint(dpi);
    owner_.environment_.Invalidate();
    if (!owner_.state_machine_.IsSurfaceActive()) {
        return;
    }
    // 图标请求分辨率跟随 DPI：按消息携带的新 DPI 立即收敛几何，再按新尺寸重取图标；
    // 形变期也立即重算，避免基础帧用新 DPI 配旧窗口尺寸绘制错位内容
    owner_.requested_icons_.clear();
    owner_.geometry_.ApplyGeometry();
    if (owner_.state_ == IslandState::Expanded && owner_.tab_ == IslandTab::Files) {
        owner_.content_controller_.RequestFileIcons();
    }
}

void IslandGeometry::OnDisplayChange() {
    // 分辨率/显示器拓扑变化由采集线程刷新完整快照后经宿主统一收敛几何，
    // 不在此处使用旧快照重新布局，避免旧 DPI 或旧工作区短暂覆盖新布局。
    owner_.environment_.Invalidate();
}

void IslandGeometry::OnSettingChange() {
    owner_.environment_.Invalidate();
}

}  // namespace gw
