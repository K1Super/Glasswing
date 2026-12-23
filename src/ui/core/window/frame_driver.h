#pragma once

#include <cstdint>

namespace gw {

// 绘制脏类型：同一帧内多次请求按位合并，帧末只兑现一次整面绘制。
enum class DrawDirty : unsigned {
    None = 0,
    Content = 1u << 0,
    Geometry = 1u << 1,
    Theme = 1u << 2,
    Presentation = 1u << 3,
};

constexpr DrawDirty operator|(DrawDirty first, DrawDirty second) {
    return static_cast<DrawDirty>(static_cast<unsigned>(first) |
                                  static_cast<unsigned>(second));
}

constexpr DrawDirty& operator|=(DrawDirty& first, DrawDirty second) {
    first = first | second;
    return first;
}

constexpr bool HasDirty(DrawDirty set, DrawDirty value) {
    return (static_cast<unsigned>(set) & static_cast<unsigned>(value)) != 0;
}

// 渲染唯一入口：登记脏标记并执行一次绘制，rendering_ 为重入令牌。
// 绘制过程中再次 RequestDraw 只保留脏标记，留到下一帧兑现，避免同帧嵌套绘制。
class FrameDriver {
public:
    FrameDriver() = default;

    void RequestDraw(DrawDirty dirty) { pending_ |= dirty; }
    void ClearPending() { pending_ = DrawDirty::None; }
    bool pending() const { return pending_ != DrawDirty::None; }
    DrawDirty pending_mask() const { return pending_; }
    bool rendering() const { return rendering_; }
    std::uint64_t generation() const { return generation_; }

    // 执行一次绘制；正在绘制时拒绝重入并保留已登记脏标记。
    template <typename Draw>
    bool Step(Draw&& draw) {
        if (rendering_) {
            return false;
        }
        rendering_ = true;
        pending_ = DrawDirty::None;
        draw();
        rendering_ = false;
        ++generation_;
        return true;
    }

private:
    bool rendering_{false};
    DrawDirty pending_{DrawDirty::None};
    std::uint64_t generation_{0};
};

// 帧循环类别：基类单一帧循环按窗口类别参数化停止条件。
enum class FrameSceneKind { Generic, Menu, Tooltip, Preview, Island, Dock };

// 帧场景快照：纯数据，不含 HWND；由窗口在推进前填充。
struct FrameScene {
    FrameSceneKind kind{FrameSceneKind::Generic};
    bool visible{false};
    bool reveal_active{false};
    bool slide_active{false};
    bool theme_transition{false};
    bool content_animation{false};
    bool dirty_pending{false};
    bool bounds_pending{false};
    bool exit_pending{false};
};

// 帧继续谓词：无动画、无内容变化、无未兑现脏标记时立即停帧。
// now 预留给阶段 3 的内容信号判定，当前判定与时间无关（纯函数）。
bool ShouldContinueFrame(const FrameScene& scene, double now);

}  // namespace gw
