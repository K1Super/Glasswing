#pragma once

#include "ui/core/composited_window.h"
#include "ui/core/theme.h"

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

// 自定义玻璃菜单：上下文动作的单一层级列表，与浮层材质一致，不使用系统菜单外观。
class MenuWindow : public CompositedWindow {
public:
    MenuWindow(Graphics& graphics, Palette palette);
    ~MenuWindow() override = default;

    bool CreateInstance();
    void SetPalette(const Palette& palette);
    void Open(POINT anchor_screen, std::vector<MenuItem> items,
              std::function<void(int)> on_select);
    void Close();
    bool open() const { return open_; }

protected:
    bool HitTest(POINT client) const override;
    bool IsInteractive(POINT client) const override;
    void Draw(Painter& painter, float width_dip, float height_dip) override;
    void OnLeftButtonDown(POINT point) override;
    bool OnLeftButtonUp(POINT point) override;
    void OnRightButtonDown(POINT point) override;
    void OnMouseMove(POINT point) override;
    void OnMouseLeave() override;
    void OnTimer(UINT timer_id) override;
    void OnCaptureChanged() override;
    void OnRevealEnded() override;

private:
    struct Row {
        RectF rect{};
        int item_index{-1};
    };

    void RebuildRows();
    int HitRow(POINT point) const;

    static constexpr UINT kWatchTimer = 0x4D41;

    Palette palette_;
    std::vector<MenuItem> items_;
    std::vector<Row> rows_;
    std::function<void(int)> on_select_;
    float height_dip_{0.0f};
    bool open_{false};
    bool closing_{false};
    bool watch_button_down_{false};
    int hover_row_{-1};
    int pressed_row_{-1};
};

}  // namespace gw
