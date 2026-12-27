#pragma once

#include "ui/island/island_collaborator.h"

#include "ui/island/island_layout.h"
#include "ui/island/island_signal.h"

namespace gw {

class Painter;

// 壳层绘制协作者：胶囊/速览/提示/展开与控件绘制，只读协调者状态。
class IslandRenderer : public IslandCollaborator {
public:
    IslandRenderer(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

    void Draw(Painter& painter, float width_dip, float height_dip);
    void DrawState(Painter& painter, IslandState state, float alpha, bool incoming);
    void DrawShell(Painter& painter, float width, float height);
    bool IsPeekLadder() const;
    float PeekFormT() const;
    void DrawPeekMorph(Painter& painter, float t, float y_offset,
                       float content_alpha = 1.0f, float brand_alpha = 1.0f,
                       bool draw_brand = true,
                       float layout_width = -1.0f,
                       bool freeze_marquee = false);
    void DrawSignal(Painter& painter);
    void DrawSignalTextOverlay(Painter& painter, const SignalSnapshot& snapshot, float alpha);
    void DrawSignalSnapshot(Painter& painter, const SignalSnapshot& snapshot, float alpha,
                            bool include_brand);
    void DrawExpanded(Painter& painter, bool allow_tab_transition);
    void DrawHeader(Painter& painter, const IslandLayout& layout);
    void DrawToast(Painter& painter, const IslandLayout& layout);
    void DrawEmptyMedia(Painter& painter, const IslandLayout& layout, float alpha = 1.0f);
    // 播放/暂停图标：播放为双竖线，暂停为三角。只用于速览与展开面板的完整控制键，
    // 常驻胶囊的指示不使用该形态。
    void DrawPlayGlyph(Painter& painter, const RectF& rect, bool playing,
                       const D2D1_COLOR_F& color, float scale);
    // 常驻胶囊的播放态指示：五条色带在播放时跳动、暂停时收敛成点阵。
    // 每条色带自带纵向渐变，五条合起来是一条从 lead 到 tail 的连续色带；
    // 体系中不存在三角形或双竖线形态的播放/暂停图标。
    void DrawSpectrumIndicator(Painter& painter, const RectF& rect, bool playing,
                               float alpha, float scale);
    void DrawSkipGlyph(Painter& painter, const RectF& rect, bool forward,
                       const D2D1_COLOR_F& color);

private:
    // 相位感知的静态标题：与合成器条带共用相位、视口、静止前缀与两端淡出。
    // 条带未接管（形变/自动收起/入场退场）时由它承接，模式切换不跳字。
    bool DrawStaticMarquee(Painter& painter, const std::wstring& title,
                           const PeekMediaLayout& layout, float opacity);
    // 指定标题宽度、周期、相位与副本数的单条标题带：
    // 换曲交叉淡化与形变收敛各自使用自己的相位/副本策略。
    bool DrawStaticMarqueeTitle(Painter& painter, const std::wstring& title,
                                float text_width, float cycle_dip, float phase_dip,
                                const PeekMediaLayout& layout, float opacity,
                                int copies);
};

}  // namespace gw
