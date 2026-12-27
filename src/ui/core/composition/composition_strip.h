#pragma once

#include <windows.h>
#include <d2d1_1.h>

#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.UI.Composition.h>

#include <memory>

namespace gw {

// 合成器条带轮播层：在 DesktopWindowTarget 的根视觉下维护
// 视口容器（圆角裁剪）→ 条带视觉（D2D Composite DESTINATION_IN 固定淡出遮罩）→
// 条带表面与笔刷无限循环偏移动画。运动由合成器按显示器节拍插值，
// 应用只在内容或几何变化时更新；全部接口只在界面线程调用，不跨线程访问。
class CompositorStrip {
public:
    // 视口与运动参数，长度均为 96 DPI 基准 DIP，坐标相对窗口左上角。
    // cycle_dip 为单份内容宽（也是动画位移终点），strip_* 与表面像素严格对应。
    struct Frame {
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
        // 起播相位（0..cycle）：提示冻结结束后从冻结相位接续，避免标题跳回起点
        float start_phase_dip{0.0f};
        bool restart_animation{false};
        // 视口整体不透明度：媒体退场时条带继续承载标题并淡出，不重栅格化文字
        float opacity{1.0f};
    };

    // Pending：效果工厂编译中；Ready：可用于滚动；
    // Failed：条带后端不可用，标题静态呈现并等待上层按退避重建
    enum class Load { Pending, Ready, Failed };

    // Applied：已显示；Skipped：前置条件不满足（未就绪或几何退化），
    // 后端仍可继续使用；Failed：合成操作异常，调用方应标记后端失败并进入退避重建
    enum class ApplyResult { Applied, Skipped, Failed };

    CompositorStrip();
    ~CompositorStrip();

    CompositorStrip(const CompositorStrip&) = delete;
    CompositorStrip& operator=(const CompositorStrip&) = delete;

    // 绑定到已创建的合成器会话与根容器；任一步失败后 load() 返回 Failed，
    // 标题静态呈现，由上层销毁本层并按退避重建。
    bool Attach(winrt::Windows::UI::Composition::Compositor const& compositor,
                winrt::Windows::UI::Composition::CompositionGraphicsDevice const& graphics_device,
                winrt::Windows::UI::Composition::ContainerVisual const& root);
    // 释放全部合成资源；必须在界面线程调用，设备丢失与窗口销毁前都要先走这里。
    void Reset();

    // 条带表面按精确像素尺寸分配：尺寸变化即重建，created 指示本次是否新建。
    bool EnsureSurface(int width_px, int height_px, bool* created);
    HRESULT BeginDraw(ID2D1DeviceContext** context, POINT* offset);
    HRESULT EndDraw();
    int surface_width() const;
    int surface_height() const;

    // 查询并推进效果工厂加载状态；Pending 超时按失败处理。
    Load load();
    // 显示条带并应用视口几何、淡出遮罩与无限循环动画。
    ApplyResult Apply(const Frame& frame);
    // 隐藏视口并停止动画；再次显示时从相位 0 重新开始。
    void Hide();
    // 运行期条带失败：标记后端不可用并隐藏，标题改静态呈现，等待上层按退避重建
    void Fail();

private:
    void StartAnimation(const Frame& frame);

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace gw
