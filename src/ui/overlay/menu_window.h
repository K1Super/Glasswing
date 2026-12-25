#pragma once

#include "ui/core/window/composited_window.h"
#include "ui/core/theme/theme.h"

#include <functional>
#include <string>
#include <vector>

namespace gw {

struct MenuItem {
    enum class Kind { Item, Separator, Header };

    Kind kind{Kind::Item};
    std::wstring label;
    bool destructive{false};
    int command{0};
};

// 菜单定位方式：任务栏图标菜单使用锚点上方居中，
// 上下文菜单与系统一致，把面板左上角放在锚点（光标）处。
enum class MenuPlacement { AboveAnchor, AtAnchor };

// 自定义玻璃菜单：上下文动作的单一层级列表，与浮层材质一致，不使用系统菜单外观。
class MenuWindow : public CompositedWindow {
public:
    MenuWindow(Graphics& graphics, ThemeKind kind, Tone system_tone);
    ~MenuWindow() override = default;

    bool CreateInstance();
    void Open(POINT anchor_screen, std::vector<MenuItem> items,
              std::function<void(int)> on_select,
              MenuPlacement placement = MenuPlacement::AboveAnchor);
    void Close();
    bool open() const { return open_; }

protected:
    bool HitTest(POINT client) const override;
    bool IsInteractive(POINT client) const override;
    void Draw(Painter& painter, float width_dip, float height_dip) override;
    FrameSceneKind frame_scene_kind() const override { return FrameSceneKind::Menu; }
    void OnLeftButtonDown(POINT point) override;
    bool OnLeftButtonUp(POINT point) override;
    void OnRightButtonDown(POINT point) override;
    void OnMouseMove(POINT point) override;
    void OnMouseLeave() override;
    void OnCaptureChanged() override;
    void OnRevealEnded() override;
    bool OnMessage(UINT message, WPARAM wparam, LPARAM lparam, LRESULT& result) override;
    void OnThemeApplied(const ThemeTokens& tokens) override;

private:
    struct Row {
        RectF rect{};
        int item_index{-1};
    };

    void RebuildRows();
    int HitRow(POINT point) const;
    // 键盘导航在可选项之间移动，分隔线与标题不参与
    void MoveHover(int delta);
    void ActivateHovered();

    Palette palette_;
    std::vector<MenuItem> items_;
    std::vector<Row> rows_;
    std::function<void(int)> on_select_;
    float height_dip_{0.0f};
    bool open_{false};
    bool closing_{false};
    int hover_row_{-1};
    int pressed_row_{-1};
};

}  // namespace gw
