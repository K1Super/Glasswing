#pragma once

namespace gw {

class DockWindow;

// 动画协作者：逐帧推进放大、运行指示与重排位移。
class DockAnimator {
public:
    explicit DockAnimator(DockWindow& owner) : owner_(owner) {}

    bool UpdateMagnify(float delta_seconds);
    bool UpdateIndicators(float delta_seconds);
    bool UpdateReorderShifts(float delta_seconds);

private:
    DockWindow& owner_;
};

}  // namespace gw
