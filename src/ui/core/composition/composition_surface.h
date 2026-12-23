#pragma once

#include "ui/core/composition/composition_strip.h"

#include <windows.h>
#include <d2d1_1.h>

#include <memory>

namespace gw {

class Graphics;

// 合成器表面后端：把窗口内容托管给 Windows.UI.Composition 的视觉树。
// 视觉树只有三层：DesktopWindowTarget → 根容器 → 基面 SpriteVisual，
// 基面内容来自 CompositionDrawingSurface，由现有 D2D 设备直接绘制。
// 条带视觉与视口遮罩挂到同一根容器下，运动交给合成器，
// 应用只在内容变化时绘制，稳定滚动期不产生任何应用帧。
class CompositorSurface {
public:
    CompositorSurface();
    ~CompositorSurface();

    CompositorSurface(const CompositorSurface&) = delete;
    CompositorSurface& operator=(const CompositorSurface&) = delete;

    // 创建合成目标、图形设备与基面视觉；任一步失败返回 false，
    // 由调用方整体回退到现有 IDComposition 路径。
    bool Create(Graphics& graphics, HWND hwnd, bool topmost);
    // 释放全部合成资源；必须在界面线程调用，设备丢失与窗口销毁前都要先走这里。
    void Reset();

    bool valid() const;

    // 表面按像素容量分配：容量覆盖当前需求即复用，不因窗口小幅变化重建。
    bool EnsureSurface(int width_px, int height_px);
    int surface_width() const;
    int surface_height() const;

    // 一帧绘制的开始与结束：BeginDraw 返回可在其上绘制 D2D 设备上下文，
    // update_offset 为该次更新在表面内的像素偏移（全表面更新时为 0）。
    HRESULT BeginDraw(ID2D1DeviceContext** context, POINT* update_offset);
    HRESULT EndDraw();

    // 视觉几何：表面像素容量换算成 DIP 尺寸，根容器按 DPI 放大，
    // 表面像素与物理像素一一对应，任意缩放下文字都不被二次采样。
    void SyncLayout(unsigned dpi);
    // 内容整体缩放：呈现动画按完整尺寸绘制后由根容器统一缩放。
    void SetContentScale(float scale);

    // 条带轮播层：视口裁剪 + 固定淡出遮罩 + 条带表面 + 无限循环偏移动画。
    // 条带表面按精确像素尺寸分配，尺寸变化即重建；created 指示本次是否新建。
    bool EnsureStripSurface(int width_px, int height_px, bool* created);
    HRESULT BeginStripDraw(ID2D1DeviceContext** context, POINT* offset);
    HRESULT EndStripDraw();
    int strip_surface_width() const;
    int strip_surface_height() const;
    // 显示条带并应用视口/遮罩/动画
    CompositorStrip::ApplyResult ApplyStrip(const CompositorStrip::Frame& frame);
    void HideStrip();
    // 运行期条带失败：标记条带后端不可用并隐藏，标题改为静态省略号
    void FailStrip();
    // 效果工厂加载状态：Failed 时标题静态呈现，并按退避重建条带层
    CompositorStrip::Load strip_load();
    // 推进条带退避判定并登记首次等待；allow_rebuild 为真且到点时才真正重建。
    // 返回 true 表示条带层已重建、加载态回到 Pending。
    bool AdvanceStripRetry(bool allow_rebuild);
    // 距离下一次条带重建的毫秒数；0 表示没有待执行的退避重建
    ULONGLONG StripRetryWaitMs() const;
    // 退避重建是否可用：诊断开关禁用或合成会话缺失时为假，调用方应停止轮询
    bool StripRetryAvailable() const;

private:
    struct Impl;
    // 把 DPI 缩放与内容缩放合成一次根容器缩放：两者都只影响合成，不触碰表面像素
    void ApplyScale();

    std::unique_ptr<Impl> impl_;
};

}  // namespace gw
