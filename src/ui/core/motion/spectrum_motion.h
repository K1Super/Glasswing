// From Uiverse.io by JkHuger - https://uiverse.io/JkHuger/sweet-starfish-100
// MIT License, Copyright (c) I've seen on a website and i recreated it but i don't remember., JkHuger (JkHuger)
#pragma once

// 播放态频谱条的纯动效模型：只由时间、条序与条数决定，与帧率、窗口和绘制后端无关。
// 输出为归一化高度，几何映射与颜色全部留给绘制层。
namespace gw::motion {

// 条数上限：小尺寸图标容纳的条数。五条在有限宽度内仍能读出从左到右的波形流动，
// 单条保持纤细，圆角端帽依赖足够的物理像素而不是条宽
constexpr int kSpectrumBars = 5;

// 采样 count 根条（1..kSpectrumBars），按从左到右写入 out，返回实际写入条数。
// 每根条是三条非整数比正弦按条序错相后的叠加，再乘中轴能量包络与极慢呼吸；
// 输出恒在 [kSpectrumCrest, kSpectrumTrough] 之间且不触边界，因此全程连续无停顿。
int SampleSpectrumBars(double time_seconds, int count, float* out);

// 采样值的有效区间：绘制层把该区间线性映射到可见高度，
// 不做二次截断，避免条在极值处出现平顶停滞
constexpr float kSpectrumTrough = 0.06f;
constexpr float kSpectrumCrest = 0.94f;

}  // namespace gw::motion
