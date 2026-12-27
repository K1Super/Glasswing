#pragma once

#include "platform/shell/icon_cache.h"
#include "ui/core/window/composited_window.h"
#include "ui/core/motion/entrance_timeline.h"
#include "ui/core/motion/hover_fade.h"
#include "ui/core/motion/logo_motion.h"
#include "ui/taskbar/dock/dock_animator.h"
#include "ui/taskbar/dock/dock_drop_controller.h"
#include "ui/taskbar/dock/dock_input_controller.h"
#include "ui/taskbar/dock/dock_indicator.h"
#include "ui/taskbar/dock/dock_layout.h"
#include "ui/taskbar/dock/dock_menu_controller.h"
#include "ui/taskbar/dock/dock_preview_coordinator.h"
#include "ui/taskbar/dock/dock_renderer.h"
#include "ui/taskbar/dock/dock_timers.h"
#include "ui/taskbar/dock/dock_tooltip_controller.h"
#include "ui/taskbar/dock/dock_view_port.h"
#include "ui/overlay/menu_window.h"
#include "ui/overlay/tooltip_window.h"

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
class DockWindow : public CompositedWindow, private DockViewPort {
public:
    DockWindow(Graphics& graphics, DockHost& host, IconCache& icons,
               ShellEnvironmentCache& environment, ThemeKind kind, Tone system_tone);
    ~DockWindow() override;

    bool CreateInstance();
    void SetModel(DockModel model);
    // 外观由应用层下发主题与系统色调，窗口内部按表面角色解析全部令牌。
    void SetAppearance(ThemeKind kind, Tone system_tone, bool animate);
    void AttachMenu(MenuWindow* menu);
    void AttachTooltip(TooltipWindow* tooltip);
    // 全局 Esc：预览打开时先关预览，不改变任务栏常驻态
    bool PreviewOpen() const;
    void ClosePreview();
    // 会话冻结：锁屏与安全桌面期间关闭浮层并停帧
    void SetSessionFrozen(bool frozen);
    // 唤醒自愈：瞬态动画落位、速度归零，悬停按真实光标重算，不按睡眠时长补帧
    void OnSystemResume();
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
    FrameSceneKind frame_scene_kind() const override { return FrameSceneKind::Dock; }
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
    // DockViewPort：协作者唯一可用的宿主能力，私有继承不进入公开面
    DockPointerState pointer_state() const override;
    bool hovered_brand() const override;
    const std::wstring& pressed_key() const override;
    bool dragging() const override;
    const std::wstring& drag_key() const override;
    void RequestFrames() override;
    void StopFrames() override;
    void Invalidate() override;
    void ApplyGeometry() override;
    void ShowFromHost(const ShowRequest& request) override;
    void HideFromHost(const ExitSpec& exit) override;
    void OpenPathAsync(const std::wstring& path) override;
    RECT window_rect() const override;
    HWND window_handle() const override;
    float effective_dpi() const override;
    float dpi_scale() const override;
    float max_width_dip() const override;
    const DockApp* app_at(int model_index) const override;
    int find_model_index_by_key(const std::wstring& key) const override;
    int pinned_index_of(int model_index) const override;
    RECT icon_screen_rect(const DockCell& cell) const override;
    void apply_foreground_active() override;
    void refresh_hover_from_cursor() override;
    void send_to_desktop_layer() override;


    float DpiScale() const;
    float MaxWidthDip() const;
    void ApplyWindowBounds();
    // 把任务栏压到普通窗口栈最底层：只在桌面悬浮，不覆盖应用窗口
    void SendToDesktopLayer();
    // 前台窗口变化时刷新每个应用的激活态，驱动原生式运行指示
    void ApplyForegroundActive();
    void RefreshActiveFromForeground();
    // 模型重建后按光标位置重新解析悬停目标，避免下标错位导致提示与高亮指向错误应用
    void RefreshHoverFromCursor();
    int FindModelIndexByKey(const std::wstring& key) const;
    RECT IconScreenRect(const DockCell& cell) const;
    const DockApp* AppAt(int model_index) const;
    int PinnedIndexOf(int model_index) const;
    // 结算事件处理期间入队的宿主动作：手势状态已完整提交，回调不会重入半途状态
    void DrainCommands();

    // 视图状态由协调者持有，协作者按构造注入的引用读写自己的域
    DockServices services_;
    DockDomains domains_;
    bool session_frozen_{false};
    DockPeers peers_;

    DockRenderer renderer_;
    DockAnimator animator_;
    DockInputController input_;
    DockPreviewCoordinator preview_coordinator_;
    DockMenuController menu_controller_;
    DockTooltipController tooltip_controller_;    DockDropController drop_controller_;
};

}  // namespace gw
