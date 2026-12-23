#pragma once

namespace gw {

class DockWindow;
class Painter;
struct EntrancePhases;
struct DockApp;
struct RectF;

// 绘制协作者：任务栏玻璃、徽记、图标格、空态与拖放指示的全部绘制，只读协调者状态。
class DockRenderer {
public:
    explicit DockRenderer(DockWindow& owner) : owner_(owner) {}

    void Draw(Painter& painter, float width_dip, float height_dip);
    void DrawGlass(Painter& painter, float width_dip, float height_dip);
    void DrawBrand(Painter& painter, const EntrancePhases& entrance);
    void DrawCells(Painter& painter, const EntrancePhases& entrance);
    void DrawEmptyHint(Painter& painter, const EntrancePhases& entrance);
    void DrawDropIndicator(Painter& painter);
    void DrawFloatingIcon(Painter& painter);
    void DrawAppIcon(Painter& painter, const DockApp& app, const RectF& icon_rect, float opacity);

private:
    DockWindow& owner_;
};

}  // namespace gw
