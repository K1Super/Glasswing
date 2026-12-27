#pragma once

#include "ui/core/render/graphics_device_rules.h"

#include <windows.h>
#include <d2d1_1.h>

#include <cstdint>

namespace gw {

// 绘制失败的最小重建单位：失败只允许在所属域内升级，禁止一处失败触发全设备重建。
enum class DrawFailureDomain { Surface, Target, Device, Content };
enum class DrawAction { Ignore, RebuildSurface, RebuildTarget, RebuildDevice, FallbackBackend };

// 纯函数：generation 不匹配说明失败属于旧设备代际，只忽略本次，不累计。
// consecutive 为包含本次在内的连续失败次数。
DrawAction DrawFailurePolicy(DrawFailureDomain domain, int consecutive, bool generation_match);

// 条带失败独立于窗口绘制失败：首次重试一次，再次失败整窗回退。
// 设备丢失直接整窗回退；consecutive 为本次之前的连续失败次数。
enum class StripFailureAction { Ignore, RetryOnce, FallbackWholeWindow };
StripFailureAction StripFailurePolicy(HRESULT hr, int consecutive);

// 绘制失败计数：按域独立累计，成功后整体归零；不持任何设备资源。
class DrawFailureTracker {
public:
    DrawAction Report(DrawFailureDomain domain, bool generation_match);
    int consecutive(DrawFailureDomain domain) const;
    void Succeeded();
    void Reset();

private:
    static constexpr int kDomainCount = 4;
    int consecutive_[kDomainCount]{};
};

// 条带层帧参数：与合成器条带实现解耦的中立数据，避免渲染层依赖合成器类型。
struct StripFrame {
    float viewport_left{0.0f};
    float viewport_top{0.0f};
    float viewport_width{0.0f};
    float viewport_height{0.0f};
    float corner_radius{0.0f};
    // 两端固定淡出宽度：必须非零且小于视口半宽，否则条带拒绝上屏
    float fade_dip{0.0f};
    float cycle_dip{0.0f};
    float strip_width_dip{0.0f};
    float strip_height_dip{0.0f};
    float speed_dip_per_second{0.0f};
    float start_phase_dip{0.0f};
    bool restart_animation{false};
};

enum class StripApply { Applied, Skipped, Failed };

// 合成器层宿主：条带表面与视口由后端托管，窗口只按能力清单调用。
class ILayerHost {
public:
    virtual ~ILayerHost() = default;
    virtual bool EnsureStrip(int width, int height) = 0;
    virtual HRESULT BeginStripDraw(ID2D1DeviceContext** context, POINT* offset) = 0;
    virtual HRESULT EndStripDraw() = 0;
    virtual StripApply ApplyStrip(const StripFrame& frame) = 0;
    virtual void HideStrip() = 0;
    virtual void FailStrip() = 0;
    virtual void RecoverStrip() = 0;
    virtual unsigned StripRetryWaitMs() const = 0;
};

// 渲染后端：目标、表面、绘制与呈现的唯一 seam。默认实现托管窗口组合资源；
// 注入实现用于测试 spy 与能力清单（A10）。
class RenderBackend {
public:
    virtual ~RenderBackend() = default;
    virtual bool EnsureTarget(HWND window) = 0;
    virtual bool EnsureSurface(int width, int height) = 0;
    virtual HRESULT BeginDraw(ID2D1DeviceContext** context, POINT* offset) = 0;
    virtual HRESULT EndDraw() = 0;
    // 呈现：内容缩放与几何同步后统一提交；返回失败供窗口按失败域处理
    virtual HRESULT Present(float content_scale, unsigned dpi) = 0;
    virtual bool SupportsCompositionLayers() const = 0;
    virtual ILayerHost* layers() = 0;
    virtual DrawFailureDomain last_domain() const = 0;

    // 失败域动作：只释放策略指定的范围，禁止扩大重建面。
    virtual void ReleaseSurface() = 0;
    virtual void ReleaseTarget() = 0;
    virtual void ReleaseDeviceResources() = 0;
    virtual void FallbackBackend() = 0;
};

// 把一次失败按策略落到后端动作上；返回实际执行的动作，供日志与单测断言。
DrawAction ApplyDrawFailure(DrawFailureTracker& tracker,
                            RenderBackend& backend,
                            DrawFailureDomain domain,
                            bool generation_match);

// 表面容量仲裁：需求、动画包络与设备代际合并为一次复用/重建/拒绝决定。
class SurfaceBroker {
public:
    enum class Kind { Reuse, Rebuild, Reject };
    struct Decision {
        Kind kind{Kind::Reject};
        int width{0};
        int height{0};
    };

    // required 为当帧需求，budget 为动画包络；current_* 为现有表面尺寸，
    // surface_generation 为表面所属设备代际。
    Decision Resolve(int required_width,
                     int required_height,
                     int budget_width,
                     int budget_height,
                     int current_width,
                     int current_height,
                     std::uint64_t surface_generation,
                     std::uint64_t device_generation) const;
};

}  // namespace gw
