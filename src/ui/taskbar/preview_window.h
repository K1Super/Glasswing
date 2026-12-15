#pragma once

#include "platform/shell_environment.h"
#include "ui/core/composited_window.h"
#include "ui/core/hover_fade.h"
#include "ui/core/theme.h"
#include "ui/taskbar/dock_model.h"
#include "ui/taskbar/preview_layout.h"
#include "ui/taskbar/preview_thumbnail_layer.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace gw {

class Painter;

// 窗口预览玻璃面板：只负责展示与命中，出现时机、指针驻留与模型同步由编排器驱动。
class PreviewWindow : public CompositedWindow {
public:
    explicit PreviewWindow(Graphics& graphics);
    ~PreviewWindow() override;

    bool CreateInstance();

    // anchor.x 为任务栏图标中心，anchor.y 为任务栏玻璃上沿；面板在两者上方展开。
    void Present(const DockApp& app, POINT anchor, const ShellEnvironment& environment);
    void SyncApp(const DockApp& app);
    void Reanchor(POINT anchor, const ShellEnvironment& environment);
    // immediate 为真时跳过退场动画，用于点击激活、任务栏隐藏等不能残留浮层的场景。
    void Dismiss(bool immediate);
    void ProbeThumbnails();

    bool open() const { return open_; }
    bool holding(const std::wstring& key) const;
    bool occupying() const;
    RECT panel_screen_rect() const { return final_rect(); }

    std::function<void(HWND)> on_activate;
    std::function<void(HWND)> on_close;
    std::function<void(const DockApp&, POINT)> on_context;
    std::function<void()> on_exhausted;
    std::function<void()> on_hidden;

protected:
    bool HitTest(POINT client) const override;
    bool IsInteractive(POINT client) const override;
    bool IsBlocked(POINT client) const override;
    void Draw(Painter& painter, float width_dip, float height_dip) override;
    void OnLeftButtonDown(POINT point) override;
    bool OnLeftButtonUp(POINT point) override;
    void OnRightClick(POINT point) override;
    void OnMiddleClick(POINT point) override;
    void OnMouseMove(POINT point) override;
    void OnMouseLeave() override;
    void OnMouseWheel(POINT point, int delta) override;
    bool OnFrame(float delta_seconds) override;
    void OnRevealFrame(float scale, float alpha) override;
    void OnRevealEnded() override;
    void OnThemeApplied(const ThemeTokens& tokens) override;

private:
    void RebuildLayout();
    void ApplyBounds();
    void RefreshHosts();
    void ShowThumbnails();
    void UpdateHover(POINT point);
    // 模型刷新或重新定位后按真实光标位置重算悬停，避免以旧客户区坐标命中错卡
    void RefreshHoverFromCursor();
    void ClearHover();
    void PruneClosing();
    bool Closing(HWND hwnd) const;
    // 关闭热区只在卡片已悬停（即 × 已可见）时可命中，避免触摸或无悬停点击
    // 落在不可见的关闭区上误关窗口
    int CloseAt(POINT point) const;
    float DipX(POINT point) const;
    float DipY(POINT point) const;
    void DrawGlass(Painter& painter, float width_dip, float height_dip);
    void DrawCards(Painter& painter);
    void DrawPlaceholder(Painter& painter, const RectF& well);
    void DrawCloseGlyph(Painter& painter, const PreviewCardLayout& card, float alpha);

    DockApp app_;
    std::vector<PreviewWindowEntry> windows_;
    PreviewLayout layout_;
    PreviewThumbnailLayer thumbs_;
    Palette palette_{};
    HoverFade hover_;
    std::map<HWND, double> closing_until_;
    POINT anchor_{};
    RECT work_{};
    unsigned environment_dpi_{96};
    int scroll_offset_{0};
    int hover_window_{-1};
    int pressed_window_{-1};
    bool pressed_close_{false};
    bool hover_close_{false};
    bool open_{false};
    bool hosts_shown_{false};
    POINT last_cursor_{};
    bool cursor_inside_{false};
};

}  // namespace gw
