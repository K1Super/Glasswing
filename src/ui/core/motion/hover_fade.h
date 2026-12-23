#pragma once

namespace gw {

// 单一悬停对象的双槽渐变：当前对象渐入，上一个对象同时渐出；以整数标识区分对象
class HoverFade {
public:
    // 设置当前悬停对象，小于 0 表示没有悬停对象
    void Set(int id);
    // 推进渐变，返回是否仍在变化
    bool Step(float delta_seconds);
    // 指定对象当前的不透明度，未参与渐变的对象为 0
    float Alpha(int id) const;
    // 清空渐变，所有对象立即回到 0
    void Reset();
    // 是否还有未静止的渐变
    bool moving() const;
    int current() const { return current_; }

private:
    int current_{-1};
    float current_alpha_{0.0f};
    int previous_{-1};
    float previous_alpha_{0.0f};
};

}  // namespace gw
