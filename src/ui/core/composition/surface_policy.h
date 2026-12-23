#pragma once

namespace gw {

// 合成表面容量策略：纯逻辑，供窗口管线与单元测试共用。
struct SurfaceExtent {
    int width{0};
    int height{0};
};

// 容量必须完整覆盖需求尺寸才能复用，不完整的表面会导致内容被裁切。
inline bool SurfaceCovers(const SurfaceExtent& existing, const SurfaceExtent& required) {
    return existing.width >= required.width && existing.height >= required.height;
}

// 动画目标窗口应把容量一次分配到最大动画包络，避免尺寸逐帧增长触发重建。
inline SurfaceExtent ResolveSurfaceCapacity(const SurfaceExtent& required,
                                            const SurfaceExtent& budget) {
    SurfaceExtent result;
    result.width = required.width > budget.width ? required.width : budget.width;
    result.height = required.height > budget.height ? required.height : budget.height;
    if (result.width < 1) {
        result.width = 1;
    }
    if (result.height < 1) {
        result.height = 1;
    }
    return result;
}

// 合成表面被放入共享纹理图集时，BeginDraw 返回的 updateOffset 是表面在图集中的
// 像素偏移；而 Direct2D 绘制变换以 DIP 为单位，必须按当前 DPI 折算成 DIP 后再平移，
// 否则非 96 DPI 下绘制内容会偏离图块并被裁切。
inline float SurfaceOffsetToDip(int offset_px, unsigned dpi) {
    const float dpi_value = static_cast<float>(dpi > 0 ? dpi : 96);
    return static_cast<float>(offset_px) * 96.0f / dpi_value;
}

}  // namespace gw
