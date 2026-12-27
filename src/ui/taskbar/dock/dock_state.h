#pragma once

// 任务栏视图状态：模型、布局动画、指针手势、外观与会话按域聚合。
// 协作者通过构造注入的引用读写自己的域，禁止直接持有窗口指针。
#include "platform/shell/icon_cache.h"
#include "ui/core/motion/entrance_timeline.h"
#include "ui/core/motion/hover_fade.h"
#include "ui/core/motion/logo_motion.h"
#include "ui/core/theme/theme.h"
#include "ui/taskbar/dock/dock_indicator.h"
#include "ui/taskbar/dock/dock_layout.h"
#include "ui/taskbar/dock/dock_preview.h"

#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace gw {

class DockAnimator;
class DockDropController;
class DockDropTarget;
class DockHost;
class DockInputController;
class DockMenuController;
class DockPreview;
class DockPreviewCoordinator;
class DockRenderer;
class DockTooltipController;
class MenuWindow;
class ShellEnvironmentCache;
class TooltipWindow;

// 宿主动作队列：事件处理内的启动/激活/固定等动作先入队，
// 处理返回后再统一结算，避免宿主回调同步重入正在变更的手势状态。
class DockCommandQueue {
public:
    void Post(std::function<void()> command) { commands_.push_back(std::move(command)); }
    bool empty() const { return commands_.empty(); }
    // 只结算入队快照：宿主回调再次入队的命令留到下一轮，避免同一调用栈递归
    void Drain();

private:
    std::deque<std::function<void()>> commands_;
};

// 浮层仲裁：菜单独占；预览期间不弹提示；提示可被预览替换。
// 生命周期策略（同父层同一时刻只允许一个子浮层）：
//   提示：失焦、指针移出、目标切换、拖拽开始即收起，可被预览或菜单替换；
//   预览：前台窗口变化、切到其他入口、菜单打开、拖拽开始即收起；
//   菜单：失去激活（点击外部/切换应用）、捕获变化、Esc、拖拽开始即关闭。
// 重排拖拽与外部文件拖入开始时，三类浮层全部收起，拖拽期间不再布防新浮层。
enum class DockOverlay { None, Menu, Preview, Tooltip };

// 应用菜单最多列出的窗口数：条目生成与激活动作共用同一上限，
// 禁止在构建与分发两处各自截断，避免菜单项与目标窗口错位。
inline constexpr std::size_t kDockMenuWindowLimit = 20;

inline std::size_t DockMenuWindowCount(std::size_t total) {
    return total < kDockMenuWindowLimit ? total : kDockMenuWindowLimit;
}

constexpr DockOverlay ResolveDockOverlay(bool menu_open, bool preview_occupying,
                                         bool tooltip_presented) {
    if (menu_open) {
        return DockOverlay::Menu;
    }
    if (preview_occupying) {
        return DockOverlay::Preview;
    }
    return tooltip_presented ? DockOverlay::Tooltip : DockOverlay::None;
}

constexpr bool DockOverlayAllows(DockOverlay requested, DockOverlay active) {
    if (requested == DockOverlay::None) {
        return false;
    }
    if (requested == active) {
        return true;
    }
    switch (active) {
        case DockOverlay::None:
            return true;
        case DockOverlay::Menu:
            return false;
        case DockOverlay::Preview:
            return requested != DockOverlay::Tooltip;
        case DockOverlay::Tooltip:
            // 菜单与预览可以替换提示；同类提示不重复弹出
            return requested != DockOverlay::Tooltip;
    }
    return false;
}

// 模型变化分层：只有身份/顺序变化才重建布局；标题、窗口与运行态变化只重绘。
enum class DockModelChange { None, ContentOnly, Structural };
DockModelChange ClassifyDockModelChange(const DockModel& previous, const DockModel& next);

// 模型域：任务栏应用集合与固定项顺序。
struct DockModelState {
    DockModel model_{};
};

// 入场规格由窗口与状态共同使用：集中定义避免两处时长漂移。
EntranceSpec DockEntranceSpec();

// 布局动画域：几何、放大弹簧、运行指示、入场时间线与宽度动画。
struct DockLayoutState {
    DockLayout layout_{};
    std::vector<float> magnify_{};
    std::vector<float> magnify_velocity_{};
    DockIndicator indicators_{};
    std::vector<DockIndicator::Target> indicator_targets_{};
    EntranceTimeline entrance_{DockEntranceSpec()};
    bool entrance_pulse_done_{false};
    bool exit_slide_pending_{false};
    float exit_slide_scale_{1.0f};
    int exit_frame_count_{0};
    float exit_max_delta_ms_{0.0f};
    double exit_last_frame_{0.0};
    std::vector<float> shifts_{};
    std::vector<std::pair<std::wstring, float>> settle_from_{};
    float scroll_offset_{0.0f};
    float brand_scale_{1.0f};
    float width_current_{0.0f};
    float width_from_{0.0f};
    float width_target_{0.0f};
    double width_started_{0.0};
    bool width_animating_{false};
};

// 指针与手势域：悬停、按下、拖拽排序、启动跳动与外部拖入。
struct DockInteractionState {
    HoverFade hover_{};
    float cursor_x_{0.0f};
    float cursor_y_{0.0f};
    bool cursor_inside_{false};
    int hover_model_{-1};
    std::wstring hover_key_{};
    bool hover_brand_{false};
    int pressed_model_{-1};
    std::wstring pressed_key_{};
    bool pressed_brand_{false};
    bool pressed_{false};
    POINT press_screen_{};
    bool dragging_{false};
    bool releasing_capture_{false};
    int drag_from_pinned_{-1};
    std::wstring drag_key_{};
    int drag_model_{-1};
    int drag_insert_{-1};
    float drag_x_{0.0f};
    bool tooltip_armed_{false};
    int launch_model_{-1};
    std::wstring launch_key_{};
    double launch_started_{0.0};
    bool launch_animating_{false};
    bool external_drag_{false};
    bool external_acceptable_{false};
    int external_insert_{-1};
    std::vector<std::wstring> external_paths_{};
    int tooltip_model_{-1};
    bool shown_{false};
};

// 外观域：主题解析结果与语义色板。
struct DockAppearanceState {
    ThemeKind kind_{ThemeKind::Glass};
    Tone system_tone_{Tone::Dark};
    Palette palette_{};
    LogoMotion logo_motion_{};
};

// 会话域：共用浮层、OLE 放置目标与宿主动作队列。
struct DockSessionState {
    MenuWindow* menu_{nullptr};
    TooltipWindow* tooltip_{nullptr};
    std::unique_ptr<DockPreview> preview_{};
    DockDropTarget* drop_target_{nullptr};
    bool drop_registered_{false};
    DockCommandQueue commands_{};
};

struct DockDomains {
    DockModelState model;
    DockLayoutState layout;
    DockInteractionState interaction;
    DockAppearanceState appearance;
    DockSessionState session;
};

// 协作者可用的平台服务与宿主动作端口。
struct DockServices {
    DockHost& host;
    IconCache& icons;
    ShellEnvironmentCache& environment;
};

// 协作者之间的窄接口：由协调者在构造完成后一次性接线。
struct DockPeers {
    DockAnimator* animator{nullptr};
    DockDropController* drop_controller{nullptr};
    DockInputController* input{nullptr};
    DockMenuController* menu{nullptr};
    DockPreviewCoordinator* preview{nullptr};
    DockRenderer* renderer{nullptr};
    DockTooltipController* tooltip{nullptr};
};

}  // namespace gw
