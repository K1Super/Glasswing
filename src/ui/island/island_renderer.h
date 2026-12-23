#pragma once

#include "ui/island/island_layout.h"
#include "ui/island/island_signal.h"

namespace gw {

class IslandWindow;
class Painter;

// 壳层绘制协作者：胶囊/速览/提示/展开与控件绘制，只读协调者状态。
class IslandRenderer {
public:
    explicit IslandRenderer(IslandWindow& owner) : owner_(owner) {}

    void Draw(Painter& painter, float width_dip, float height_dip);
    void DrawState(Painter& painter, IslandState state, float alpha, bool incoming);
    void DrawShell(Painter& painter, float width, float height);
    bool IsPeekLadder() const;
    float PeekFormT() const;
    void DrawPeekMorph(Painter& painter, float t, float y_offset,
                       float content_alpha = 1.0f, float brand_alpha = 1.0f,
                       bool draw_brand = true,
                       float layout_width = -1.0f,
                       bool freeze_marquee = false, double frozen_clock = 0.0);
    void DrawSignal(Painter& painter);
    void DrawSignalTextOverlay(Painter& painter, const SignalSnapshot& snapshot, float alpha);
    void DrawSignalSnapshot(Painter& painter, const SignalSnapshot& snapshot, float alpha,
                            bool include_brand);
    void DrawExpanded(Painter& painter, bool allow_tab_transition);
    void DrawHeader(Painter& painter, const IslandLayout& layout);
    void DrawToast(Painter& painter, const IslandLayout& layout);
    void DrawEmptyMedia(Painter& painter, const IslandLayout& layout);
    void DrawPlayGlyph(Painter& painter, const RectF& rect, bool playing,
                       const D2D1_COLOR_F& color, float scale);
    void DrawSkipGlyph(Painter& painter, const RectF& rect, bool forward,
                       const D2D1_COLOR_F& color);

private:
    IslandWindow& owner_;
};

}  // namespace gw
