#pragma once

#include "platform/icon_cache.h"
#include "ui/core/composited_window.h"
#include "ui/core/entrance_timeline.h"
#include "ui/core/hover_fade.h"
#include "ui/core/logo_motion.h"
#include "ui/taskbar/dock_indicator.h"
#include "ui/taskbar/dock_layout.h"
#include "ui/taskbar/menu_window.h"
#include "ui/taskbar/tooltip_window.h"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace gw {

class DockDropTarget;
class DockPreview;
class ShellEnvironmentCache;

// 任务栏宿主：窗口只发起语义动作，固定项持久化、应用启动与窗口激活由应用层负责。
class DockHost {
public:
    virtual ~DockHost() = default;
    virtual void DockLaunch(const DockApp& app) = 0;
    virtual void DockActivate(const DockApp& app) = 0;
    virtual void DockActivateWindow(HWND window) = 0;
    virtual void DockCloseWindows(const std::vector<RunningWindow>& windows) = 0;
    virtual void DockReveal(const std::wstring& target) = 0;
    virtual void DockPin(const DockApp& app) = 0;
    virtual void DockUnpin(const std::wstring& key) = 0;
    virtual void DockMovePinned(int from, int to) = 0;
    virtual void DockAddDroppedPaths(const std::vector<std::wstring>& paths, int insert_index) = 0;
};

// 悬浮任务栏：不接管原生任务栏；玻璃功能层、固定与运行应用、拖入固定、拖动排序、
// 悬停放大与名称提示全部在独立顶层窗口中完成。
class DockWindow : public CompositedWindow {
public:
    DockWindow(Graphics& graphics, DockHost& host, IconCache& icons,
               ShellEnvironmentCache& environment);
    ~DockWindow() override;

    bool CreateInstance();
    void SetModel(DockModel model);
    // 外观由应用层统一解析为令牌后下发；浮层令牌继承任务栏已解析的色调。
    void SetAppearance(ThemeKind kind, Tone system_tone, const SceneSample& sample,
                       bool animate);
    void SetSceneSample(const SceneSample& sample, bool animate);
    bool ProbePaused() const;
    void AttachMenu(MenuWindow* menu) { menu_ = menu; }
    void AttachTooltip(TooltipWindow* tooltip) { tooltip_ = tooltip; }
    void Reposition();
    // 显示环境快照更新后收敛任务栏与已打开预览浮层的几何
    void ApplyEnvironmentGeometry();
    void ShowAnimated();
    // time_scale 压缩全部退场时长：关机/注销使用更短的收回节奏
    void HideAnimated(float time_scale = 1.0f);
    // 前台窗口变化事件：由系统事件驱动，模态对话框等子窗口同样维持激活指示
    void OnForegroundChanged();

    // OLE 拖放目标使用：外部路径进入、移动、离开与落下。
    void ExternalDragEnter(std::vector<std::wstring> paths);
    void ExternalDragOver(POINT screen_point, bool acceptable);
    void ExternalDragLeave();
    void ExternalDrop(POINT screen_point, bool acceptable);

protected:
    bool HitTest(POINT client) const override;
    bool IsInteractive(POINT client) const override;
    void DesiredSurfaceCapacity(int required_width,
                                int required_height,
                                int* capacity_width,
                                int* capacity_height) const override;
    void Draw(Painter& painter, float width_dip, float height_dip) override;
    void OnLeftButtonDown(POINT point) override;
    bool OnLeftButtonUp(POINT point) override;
    void OnRightClick(POINT point) override;
    void OnMouseMove(POINT point) override;
    void OnMouseLeave() override;
    void OnMouseWheel(POINT point, int delta) override;
    void OnTimer(UINT timer_id) override;
    bool OnFrame(float delta_seconds) override;
    void OnDpiChanged(unsigned dpi) override;
    void OnDisplayChange() override;
    void OnSettingChange() override;
    void OnCaptureChanged() override;
    void OnThemeApplied(const ThemeTokens& tokens) override;

private:
    friend class DockDropTarget;

    float DpiScale() const;
    float MaxWidthDip() const;
    void ApplyWindowBounds();
    // 把任务栏压到普通窗口栈最底层：只在桌面悬浮，不覆盖应用窗口
    void SendToDesktopLayer();
    // 前台窗口变化时刷新每个应用的激活态，驱动原生式运行指示
    void ApplyForegroundActive();
    void RefreshActiveFromForeground();
    void UpdateHoverFromPoint(float x, float y);
    // 模型重建后按光标位置重新解析悬停目标，避免下标错位导致提示与高亮指向错误应用
    void RefreshHoverFromCursor();
    void ArmTooltipTimer();
    void DisarmTooltipTimer();
    int FindModelIndexByKey(const std::wstring& key) const;
    // 悬停放大：按光标距离计算目标倍率，用弹簧推进，形成连续的整排波浪
    bool UpdateMagnify(float delta_seconds);
    // 运行指示：运行、前台激活与悬停三种程度平滑过渡
    bool UpdateIndicators(float delta_seconds);
    bool UpdateReorderShifts(float delta_seconds);
    void ShowTooltipForHover();
    void HideTooltip();
    // 悬停到点后的唯一出口：运行中应用进入窗口预览，其余应用维持名称提示
    void ShowHoverContent();
    void DismissPreview(bool immediate);
    void NotifyPreviewHover(const DockApp* app);
    void NotifyPreviewModel();
    void ReanchorPreview();
    void OnPreviewHidden();
    void OnPreviewActivate(HWND window);
    void OnPreviewClose(HWND window);
    void OnPreviewContext(const DockApp& app, POINT point);
    const DockCell* CellForModel(int model_index) const;
    POINT PreviewAnchor(int model_index) const;
    void OpenMenuForApp(const DockApp& app, POINT screen_point);
    void StartReorder();
    void UpdateReorder(float x);
    // 溢出滚动：按像素位移滚动图标列并重算布局，位移始终夹在 [0, scroll_max]
    void ScrollDockBy(float delta_dip);
    void FinishReorder(bool leave_dock);
    // 落位动画：把释放瞬间的视觉中心换算成新格位上的位移，再缓动归零
    void ApplySettleOffsets();
    // 拖出判定带容差：排序时的轻微越界不应被当成取消固定
    bool ReleasedOutside(POINT client) const;
    void CancelInteraction();
    RECT IconScreenRect(const DockCell& cell) const;
    const DockApp* AppAt(int model_index) const;
    int PinnedIndexOf(int model_index) const;
    void DrawGlass(Painter& painter, float width_dip, float height_dip);
    void DrawBrand(Painter& painter, const EntrancePhases& entrance);
    void DrawCells(Painter& painter, const EntrancePhases& entrance);
    void DrawEmptyHint(Painter& painter, const EntrancePhases& entrance);
    void DrawDropIndicator(Painter& painter);
    void DrawFloatingIcon(Painter& painter);
    void DrawAppIcon(Painter& painter, const DockApp& app, const RectF& icon_rect,
                     float opacity);

    static constexpr UINT kHoverTimer = 0x4451;

    DockHost& host_;
    IconCache& icons_;
    ShellEnvironmentCache& environment_;
    MenuWindow* menu_{nullptr};
    TooltipWindow* tooltip_{nullptr};
    // 窗口预览会话：悬停延迟由本窗口的 kHoverTimer 触发，驻留轮询由编排器自理
    std::unique_ptr<DockPreview> preview_;
    ThemeKind kind_{ThemeKind::Adaptive};
    Tone system_tone_{Tone::Dark};
    Tone preferred_tone_{Tone::Dark};
    SceneSample scene_{};
    Palette palette_{};
    // 品牌徽记的振翅形态：悬浮、按压与点击由同一能量状态驱动
    LogoMotion logo_motion_;
    DockModel model_;
    DockLayout layout_;
    HoverFade hover_;
    // 每个图标格的弹簧倍率与速度：悬浮放大不屈从于悬停渐变，独立连续推进
    std::vector<float> magnify_;
    std::vector<float> magnify_velocity_;
    // 运行指示：出现/消失与短横线/完整横线两组程度均按帧连续推进
    DockIndicator indicators_;
    // 每帧复用的指示目标，避免热路径反复分配
    std::vector<DockIndicator::Target> indicator_targets_;
    // 入场/退场时间线：壳体位移、内容错峰与收回共用同一时间轴
    EntranceTimeline entrance_{DockEntranceSpec()};
    bool entrance_pulse_done_{false};
    bool exit_slide_pending_{false};
    float exit_slide_scale_{1.0f};
    // 退场帧统计：滑动卡顿需要运行时帧间隔证据，退场结束记录一条汇总
    int exit_frame_count_{0};
    float exit_max_delta_ms_{0.0f};
    double exit_last_frame_{0.0};
    static EntranceSpec DockEntranceSpec();
    std::vector<float> shifts_;
    // 释放瞬间每个固定项的视觉中心：模型更新后换算成位移，保证落位连续
    std::vector<std::pair<std::wstring, float>> settle_from_;
    // 图标列横向滚动位移：只有溢出（项数超出可用宽度）时才可能非零
    float scroll_offset_{0.0f};
    float brand_scale_{1.0f};
    float width_current_{0.0f};
    float width_from_{0.0f};
    float width_target_{0.0f};
    double width_started_{0.0};
    bool width_animating_{false};
    float cursor_x_{0.0f};
    float cursor_y_{0.0f};
    bool cursor_inside_{false};
    int hover_model_{-1};
    std::wstring hover_key_;
    bool hover_brand_{false};
    int pressed_model_{-1};
    std::wstring pressed_key_;
    bool pressed_brand_{false};
    bool pressed_{false};
    POINT press_screen_{};
    bool dragging_{false};
    bool releasing_capture_{false};
    int drag_from_pinned_{-1};
    std::wstring drag_key_;
    int drag_model_{-1};
    int drag_insert_{-1};
    float drag_x_{0.0f};
    bool tooltip_armed_{false};
    // 启动跳动按稳定键定位：模型重建导致下标移动时动画不会落到别的图标
    int launch_model_{-1};
    std::wstring launch_key_;
    double launch_started_{0.0};
    bool launch_animating_{false};
    bool external_drag_{false};
    bool external_acceptable_{false};
    int external_insert_{-1};
    std::vector<std::wstring> external_paths_;
    int tooltip_model_{-1};
    bool shown_{false};
    DockDropTarget* drop_target_{nullptr};
    bool drop_registered_{false};
};

}  // namespace gw
