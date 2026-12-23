#pragma once

#include "ui/core/geometry/geometry.h"
#include "ui/island/island_collaborator.h"

#include <windows.h>

#include <d2d1.h>

#include <string>

namespace gw {

class Painter;

// 轮播协作者：请求登记、栅格缓存、轮询、条带重建与冻结补偿。
class IslandMarquee : public IslandCollaborator {
public:
    IslandMarquee(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

    void BeginFrame();
    // 登记本帧轮播需求：返回 true 表示条带已接管标题，
    // 绘制层不再绘制静态省略号；其余情况一律静态呈现，不产生应用帧
    bool RegisterFrameRequest(Painter& painter,
                              const std::wstring& title,
                              float text_left,
                              float text_span,
                              const RectF& title_band,
                              float content,
                              bool freeze_marquee,
                              float opacity = 1.0f);
    HRESULT ApplyMarqueeStrip(Painter& painter);
    void UpdateMarqueePoll();
    void StopMarqueePoll();
    HRESULT DrawCompositorLayers(Painter& painter);
    void CompensateMarqueeFreeze(double now);
    void OnStripPollTimer();

private:
    // 条带是否已就绪可接管标题：只有 Ready 才允许条带滚动
    bool StripReady();
    bool MarqueeStripStable() const;
    // 布防条带轮询：渲染帧与定时器共用同一入口，同间隔不重复装箱
    void ArmMarqueePoll(unsigned interval);

};

}  // namespace gw
