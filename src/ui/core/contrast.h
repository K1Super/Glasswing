#pragma once

#include <d2d1.h>

namespace gw::contrast {

// 线性光空间的光度工具：主题治理只以相对亮度与对比度为依据，
// 所有插值与合成都在线性光里完成，避免黑到白的过渡在中段发灰。
float SrgbToLinear(float value);
float LinearToSrgb(float value);
float RelativeLuminance(const D2D1_COLOR_F& color);
float ContrastRatio(float first_luminance, float second_luminance);
// 遮盖层覆盖在背景上的有效亮度：两者均为线性相对亮度。
float EffectiveLuminance(float backdrop_luminance, float cover_luminance, float cover_alpha);

D2D1_COLOR_F WithAlpha(const D2D1_COLOR_F& color, float alpha);
D2D1_COLOR_F CompositeOver(const D2D1_COLOR_F& top, const D2D1_COLOR_F& bottom);
// 线性光插值；透明度按线性插值，颜色通道先转线性再混合。
D2D1_COLOR_F MixLinear(const D2D1_COLOR_F& from, const D2D1_COLOR_F& to, float unit);
// 过渡期间的颜色量化：令牌每帧变化时不得让画刷缓存无限细分。
D2D1_COLOR_F Quantize(const D2D1_COLOR_F& color);

// 达到指定对比度所需的墨色亮度：浅墨取最小亮度，深墨取最大亮度。
float RequiredInkLuminance(float background_luminance, float ratio, bool light_ink);
// 把颜色沿锚点（浅墨为白、深墨为黑）推到目标亮度，保留色相走势。
D2D1_COLOR_F LiftTowardLuminance(const D2D1_COLOR_F& color,
                                 float target_luminance,
                                 bool light_ink);

}  // namespace gw::contrast
