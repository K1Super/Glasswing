#pragma once

#include "platform/icon_cache.h"
#include "ui/core/composited_window.h"
#include "ui/core/hover_fade.h"
#include "ui/core/logo_motion.h"
#include "ui/taskbar/dock_layout.h"
#include "ui/taskbar/menu_window.h"
#include "ui/taskbar/tooltip_window.h"

#include <string>
#include <vector>

namespace gw {

class DockDropTarget;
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
    DockWindow(Graphics& graphics, DockHost& host, IconCache& icons, Theme theme,
               ShellEnvironmentCache& environment);
    ~DockWindow() override;

    bool CreateInstance();
    void SetModel(DockModel model);
    void SetTheme(Theme theme);
    void AttachMenu(MenuWindow* menu) { menu_ = menu; }
    void AttachTooltip(TooltipWindow* tooltip) { tooltip_ = tooltip; }
    void Reposition();
    void ShowAnimated();
    void HideAnimated();

    // OLE 拖放目标使用：外部路径进入、移动、离开与落下。
    void ExternalDragEnter(std::vector<std::wstring> paths);
    void ExternalDragOver(POINT screen_point, bool acceptable);
    void ExternalDragLeave();
    void ExternalDrop(POINT screen_point, bool acceptable);

protected:
    bool HitTest(POINT client) const override;
    bool IsInteractive(POINT client) const override;
    void Draw(Painter& painter, float width_dip, float height_dip) override;
    void OnLeftButtonDown(POINT point) override;
    bool OnLeftButtonUp(POINT point) override;
    void OnRightClick(POINT point) override;
    void OnMouseMove(POINT point) override;
    void OnMouseLeave() override;
    void OnTimer(UINT timer_id) override;
    bool OnFrame(float delta_seconds) override;
    void OnDpiChanged(unsigned dpi) override;
    void OnDisplayChange() override;
    void OnSettingChange() override;
    void OnCaptureChanged() override;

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
    void OpenMenuFor(int model_index, POINT screen_point);
    void StartReorder();
    void UpdateReorder(float x);
    void FinishReorder();
    void CancelInteraction();
    RECT IconScreenRect(const DockCell& cell) const;
    const DockApp* AppAt(int model_index) const;
    int PinnedIndexOf(int model_index) const;
    void DrawGlass(Painter& painter, float width_dip, float height_dip);
    void DrawBrand(Painter& painter);
    void DrawCells(Painter& painter);
    void DrawEmptyHint(Painter& painter);
    void DrawDropIndicator(Painter& painter);
    void DrawFloatingIcon(Painter& painter);
    void DrawAppIcon(Painter& painter, const DockApp& app, const RectF& icon_rect,
                     float opacity);

    static constexpr UINT kHoverTimer = 0x4451;
    static constexpr UINT kActiveTimer = 0x4452;

    DockHost& host_;
    IconCache& icons_;
    ShellEnvironmentCache& environment_;
    MenuWindow* menu_{nullptr};
    TooltipWindow* tooltip_{nullptr};
    Theme theme_{Theme::Dark};
    Palette palette_{};
    // 品牌徽记的振翅形态：悬浮、按压与点击由同一能量状态驱动
    LogoMotion logo_motion_;
    DockModel model_;
    DockLayout layout_;
    HoverFade hover_;
    // 每个图标格的弹簧倍率与速度：悬浮放大不屈从于悬停渐变，独立连续推进
    std::vector<float> magnify_;
    std::vector<float> magnify_velocity_;
    // 运行指示程度：0 为短横线，1 为前台激活/悬停的完整横线
    std::vector<float> indicator_;
    std::vector<float> shifts_;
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
    int launch_model_{-1};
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
