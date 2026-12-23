#pragma once

#include "ui/core/theme/theme.h"

namespace gw {

// 主题令牌过渡：只改颜色、透明度、颗粒与模糊开关，不触碰几何与文本布局。
// 颜色在线性光空间插值并量化到 8bit，确保画刷缓存不会被逐帧的浮点差异撑爆。
class ThemeTransition {
public:
    void Snap(const ThemeTokens& tokens);
    void Start(const ThemeTokens& target, double now, bool animate);
    ThemeTokens Sample(double now) const;
    bool active(double now) const;
    float Progress(double now) const;
    const ThemeTokens& target() const { return to_; }

private:
    static constexpr float kDurationSeconds = 0.26f;

    ThemeTokens from_;
    ThemeTokens to_;
    double started_{0.0};
    bool running_{false};
};

ThemeTokens MixTokens(const ThemeTokens& from, const ThemeTokens& to, float unit);

}  // namespace gw
