#pragma once

#include "ui/core/theme/theme.h"
#include "ui/taskbar/preview/preview_window.h"

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

namespace gw {

class ShellEnvironmentCache;
struct DockApp;
struct DockModel;

// 预览会话编排：悬停到点后的呈现、指针驻留、模型/前台变化、抑制与探活。
// 所有定时器挂在任务栏宿主窗口上，本对象不额外创建消息窗口。
class DockPreview {
public:
    DockPreview(Graphics& graphics, HWND dock_window, ShellEnvironmentCache& environment,
                ThemeKind kind, Tone system_tone);
    ~DockPreview();

    DockPreview(const DockPreview&) = delete;
    DockPreview& operator=(const DockPreview&) = delete;

    bool CreateInstance();
    void SetThemeTokens(const ThemeTokens& tokens, bool animate);

    void SetActivateHandler(std::function<void(HWND)> handler);
    void SetCloseHandler(std::function<void(HWND)> handler);
    void SetContextHandler(std::function<void(const DockApp&, POINT)> handler);
    void SetHiddenHandler(std::function<void()> handler);

    // anchor.x 为图标中心，anchor.y 为任务栏玻璃上沿；icon_rect 为图标屏幕矩形，用于驻留判定。
    // 没有可渲染窗口时返回 false，调用方应回退到提示而不是隐藏提示。
    bool Present(const DockApp& app, POINT anchor, const RECT& icon_rect);
    void OnHoverChanged(const DockApp* app);
    void OnModelChanged(const DockModel& model);
    void OnForegroundChanged();
    void Dismiss();
    bool OnTimer(UINT timer_id);
    bool occupying() const;
    bool holding(const std::wstring& key) const;
    bool suppressed(const std::wstring& key) const;
    // Esc 关闭后抑制同一图标重开，直到指针离开或抑制到期
    void SuppressCurrent();
    void Reanchor(POINT anchor, const RECT& icon_rect);

private:
    void StartWatch();
    void StopWatch();
    void WatchTick();

    HWND dock_window_{nullptr};
    Graphics& graphics_;
    ShellEnvironmentCache& environment_;
    std::unique_ptr<PreviewWindow> panel_;
    // 预览面板令牌：构造期按当前主题解析，面板重建时直接复用，不会回退到默认主题。
    ThemeTokens tokens_{};
    std::wstring key_;
    RECT icon_rect_{};
    HWND foreground_{nullptr};
    double outside_since_{0.0};
    int probe_ticks_{0};
    bool timer_active_{false};
    std::wstring suppressed_key_;
    double suppressed_until_{0.0};
    std::function<void(HWND)> activate_handler_;
    std::function<void(HWND)> close_handler_;
    std::function<void(const DockApp&, POINT)> context_handler_;
    std::function<void()> hidden_handler_;
};

}  // namespace gw
