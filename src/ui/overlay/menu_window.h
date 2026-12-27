#pragma once

#include "ui/core/window/a11y.h"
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
    // 不可逆动作的就地确认：首次激活只切换为确认文案，再次激活才执行；
    // 关闭菜单（Esc、失焦、点击外部）即放弃，不保留任何确认态
    bool requires_confirmation{false};
    bool confirmed{false};
    std::wstring confirm_label;
    int command{0};
};

// 菜单项激活决策：需要确认且尚未确认时只布防，其余情况直接执行
enum class MenuItemActivation { Execute, ArmConfirmation };

inline MenuItemActivation DecideMenuItemActivation(bool requires_confirmation, bool confirmed) {
    return requires_confirmation && !confirmed ? MenuItemActivation::ArmConfirmation
                                               : MenuItemActivation::Execute;
}

// 菜单定位方式：任务栏图标菜单使用锚点上方居中，
// 上下文菜单与系统一致，把面板左上角放在锚点（光标）处。
enum class MenuPlacement { AboveAnchor, AtAnchor };

// 自定义玻璃菜单：上下文动作的单一层级列表，与浮层材质一致，不使用系统菜单外观。
class MenuWindow : public CompositedWindow {
public:
    MenuWindow(Graphics& graphics, ThemeKind kind, Tone system_tone);
    ~MenuWindow() override;

    bool CreateInstance();
    // 供应方用于语言切换时就地重建条目：菜单打开期间也能同步到新文案
    void Open(POINT anchor_screen, std::vector<MenuItem> items,
              std::function<void(int)> on_select,
              MenuPlacement placement = MenuPlacement::AboveAnchor,
              std::function<std::vector<MenuItem>()> rebuild = {});
    void Close();
    bool open() const { return open_; }
    // 第一批 UIA：按当前条目生成菜单项描述（分隔线不参与朗读）
    std::vector<a11y::Node> AccessibilityItems() const;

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
    void OnDpiChanged(unsigned dpi) override;
    void OnDisplayChange() override;
    bool OnMessage(UINT message, WPARAM wparam, LPARAM lparam, LRESULT& result) override;
    void OnThemeApplied(const ThemeTokens& tokens) override;
    void OnLanguageChanged() override;

private:
    struct Row {
        RectF rect{};
        int item_index{-1};
    };

    void RebuildRows();
    int HitRow(POINT point) const;
    // 菜单项激活的唯一入口：键盘回车与鼠标抬起共用确认决策与执行路径
    void ActivateRow(int row);
    // 按当前锚点、定位方式与显示器 DPI 重新计算面板几何并夹取到工作区内；
    // 打开、DPI 变化与显示器变化共用同一入口，已打开菜单不会越界或错位。
    void PlaceFloating();
    // 键盘导航在可选项之间移动，分隔线与标题不参与
    void MoveHover(int delta);
    void ActivateHovered();

    Palette palette_;
    std::vector<MenuItem> items_;
    std::vector<Row> rows_;
    std::function<void(int)> on_select_;
    // 语言切换重建供应方：打开时由调用方提供，关闭即失效
    std::function<std::vector<MenuItem>()> rebuild_;
    float height_dip_{0.0f};
    POINT anchor_screen_{};
    MenuPlacement placement_{MenuPlacement::AboveAnchor};
    bool open_{false};
    bool closing_{false};
    int hover_row_{-1};
    int pressed_row_{-1};
};

}  // namespace gw
