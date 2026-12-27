#pragma once

#include "platform/desktop/shell_environment.h"
#include "ui/core/window/a11y.h"
#include "ui/core/window/composited_window.h"
#include "ui/core/motion/hover_fade.h"
#include "ui/core/theme/theme.h"
#include "ui/taskbar/model/dock_model.h"
#include "ui/taskbar/preview/preview_layout.h"
#include "ui/taskbar/preview/preview_thumbnail_layer.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace gw {

class Painter;

// 窗口预览玻璃面板：只负责展示与命中，出现时机、指针驻留与模型同步由编排器驱动。
class PreviewWindow : public CompositedWindow {
public:
    PreviewWindow(Graphics& graphics, ThemeKind kind, Tone system_tone);
    ~PreviewWindow() override;

    bool CreateInstance();

    // anchor.x 为任务栏图标中心，anchor.y 为任务栏玻璃上沿；面板在两者上方展开。
    // 没有可渲染窗口（cloaked 最小化窗口等）时返回 false，由调用方回退到提示。
    bool Present(const DockApp& app, POINT anchor, const ShellEnvironment& environment);
    void SyncApp(const DockApp& app);
    void Reanchor(POINT anchor, const ShellEnvironment& environment);
    // 预览作为一个完整单元即时收起，不留退场淡出与画面溶解
    void Dismiss();
    void ProbeThumbnails();

    bool open() const { return open_; }
    bool holding(const std::wstring& key) const;
    bool occupying() const;
    RECT panel_screen_rect() const { return final_rect(); }
    // 第一批 UIA：预览关闭按钮的描述（名称按当前语言解析）
    a11y::Node AccessibilityClose() const;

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
    void OnRevealEnded() override;
    void OnThemeApplied(const ThemeTokens& tokens) override;
    FrameSceneKind frame_scene_kind() const override { return FrameSceneKind::Preview; }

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
    // 测量当前可见窗口的真实画面尺寸，供自适应卡片生成；返回尺寸是否发生变化
    bool MeasureVisibleSources();
    float WorkWidthDip() const;
    // 面板关闭按钮的动作目标：优先指针进入关闭按钮前悬停的卡片，其次当前卡片，最后首张
    HWND CloseTarget() const;
    float DipX(POINT point) const;
    float DipY(POINT point) const;
    void DrawGlass(Painter& painter, float width_dip, float height_dip);
    void DrawCards(Painter& painter);
    void DrawCloseGlyph(Painter& painter, float alpha);

    DockApp app_;
    std::vector<PreviewWindowEntry> windows_;
    PreviewLayout layout_;
    PreviewThumbnailLayer thumbs_;
    Palette palette_{};
    HoverFade hover_;
    // 面板级悬停：关闭按钮只在指针位于预览面板内时淡入
    HoverFade panel_hover_;
    // 关闭按钮自身的圆形选中背景
    HoverFade close_hover_;
    HWND close_target_{nullptr};
    // 每个窗口的真实画面尺寸：卡片按它自适应，完整显示且填满画面区
    std::map<HWND, SIZE> source_sizes_;
    // 标题轮播：只对当前悬停卡片推进，避免一排标题同时滚动造成杂乱
    int marquee_window_{-1};
    std::wstring marquee_text_;
    float marquee_text_width_{0.0f};
    // 测量标题宽度时使用的 DPI：DPI 变化必须重测并重置起点
    unsigned marquee_dpi_{0};
    double marquee_started_{0.0};
    bool marquee_active_{false};
    bool marquee_probe_{false};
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
