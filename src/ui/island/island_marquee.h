#pragma once

#include "ui/core/geometry/geometry.h"

#include <windows.h>

#include <d2d1.h>

#include <string>

namespace gw {

class IslandWindow;
class Painter;

// 合成器条带轮播后端状态。
enum class MarqueeBackend { Unavailable, Pending, Ready };

// 条带请求：由绘制帧登记，DrawCompositorLayers 落地到合成器。
struct MarqueeStripRequest {
    bool visible{false};
    std::wstring title;
    float text_width{0.0f};
    float left{0.0f};
    float top{0.0f};
    float width{0.0f};
    float height{0.0f};
    D2D1_COLOR_F color{};
};

// 绘制帧消费的轮播裁决结果：条带归属、整窗回退滚动与测宽/相位。
struct MarqueeDrawState {
    bool strip{false};
    bool strip_owns{false};
    bool scroll{false};
    float measured_width{0.0f};
    float cycle{0.0f};
    double elapsed{0.0};
};

// 轮播协作者：请求登记、栅格缓存、轮询与冻结补偿。
class IslandMarquee {
public:
    explicit IslandMarquee(IslandWindow& owner) : owner_(owner) {}

    void BeginFrame();
    double FreezeStarted() const;
    MarqueeDrawState RegisterFrameRequest(Painter& painter,
                                          const std::wstring& title,
                                          float text_left,
                                          float text_span,
                                          const RectF& title_band,
                                          float content,
                                          bool media,
                                          bool freeze_marquee,
                                          double frozen_clock);
    MarqueeBackend MarqueeBackendState();
    bool MarqueeStripStable() const;
    HRESULT ApplyMarqueeStrip(Painter& painter);
    void UpdateMarqueePoll();
    void StopMarqueePoll();
    HRESULT DrawCompositorLayers(Painter& painter);
    void CompensateMarqueeFreeze(double now);
    void OnStripPollTimer();

private:
    IslandWindow& owner_;
};

}  // namespace gw
