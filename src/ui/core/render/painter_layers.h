#pragma once

#include <cstdint>

namespace gw {

// 绘制层栈：圆角裁剪、轴对齐裁剪与不透明度层的成对计数。
// 纯逻辑、不持 D2D 资源；Painter 用它做前置守卫与帧末不平衡断言。
class LayerStack {
public:
    static constexpr int kMaxRoundedDepth = 4;
    static constexpr int kMaxAxisDepth = 4;

    bool PushRounded() {
        if (rounded_ >= kMaxRoundedDepth) {
            return false;
        }
        ++rounded_;
        return true;
    }
    bool PopRounded() {
        if (rounded_ <= 0) {
            return false;
        }
        --rounded_;
        return true;
    }
    bool PushAxis() {
        if (axis_ >= kMaxAxisDepth) {
            return false;
        }
        ++axis_;
        return true;
    }
    bool PopAxis() {
        if (axis_ <= 0) {
            return false;
        }
        --axis_;
        return true;
    }
    bool PushOpacity() {
        if (opacity_) {
            return false;
        }
        opacity_ = true;
        return true;
    }
    bool PopOpacity() {
        if (!opacity_) {
            return false;
        }
        opacity_ = false;
        return true;
    }

    int rounded_depth() const { return rounded_; }
    int axis_depth() const { return axis_; }
    bool opacity_active() const { return opacity_; }
    bool Balanced() const { return rounded_ == 0 && axis_ == 0 && !opacity_; }
    void Reset() {
        rounded_ = 0;
        axis_ = 0;
        opacity_ = false;
    }

private:
    int rounded_{0};
    int axis_{0};
    bool opacity_{false};
};

// 子表面绘制前置条件：层栈必须全部归零，且设备代际与绑定帧一致。
// 纯函数便于单测穷举，Painter 在绑定子表面上下文前调用。
inline bool SubsurfaceFrameAllowed(int rounded_depth,
                                   int axis_depth,
                                   bool opacity_active,
                                   std::uint64_t bound_generation,
                                   std::uint64_t requested_generation) {
    return rounded_depth == 0 && axis_depth == 0 && !opacity_active &&
           bound_generation != 0 && bound_generation == requested_generation;
}

}  // namespace gw
