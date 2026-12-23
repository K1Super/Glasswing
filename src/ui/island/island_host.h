#pragma once

// 灵动岛宿主端口：协作者唯一可用的宿主能力，由 IslandWindow 私有继承实现。
// 契约见 docs/top-tier-production-plan.md D3.2；协作者不得持有窗口指针。
#include "ui/core/theme/theme.h"
#include "ui/core/window/presence_controller.h"

#include <windows.h>

#include <cstdint>
#include <string>

namespace gw {

class CompositorSurface;
class Graphics;
enum class ResetKind;

class IslandHost {
public:
    virtual ~IslandHost() = default;

    // 可交互资格：呈现已收敛且窗口处于可见状态
    virtual bool interactive() const = 0;
    // 名称固定为 presence_state()：避免与 CompositedWindow 的同名呈现查询混淆
    virtual PresenceState presence_state() const = 0;
    virtual void RequestFrames() = 0;
    virtual void StopFrames() = 0;
    virtual void Invalidate() = 0;
    virtual void ApplyGeometry() = 0;
    virtual void ShowFromHost(const ShowRequest& request) = 0;
    virtual void HideFromHost(const ExitSpec& exit) = 0;
    // 顶部滑动入场：偏移为负表示从屏幕上方滑入，协作者只表达行程与时长
    virtual void SlideInFromHost(int hide_offset_px, float duration_seconds) = 0;
    // 跳过动画的直接展示与隐藏：转换表中的 ShowNow/HideNow 事件
    virtual void ShowNow() = 0;
    virtual void HideNow() = 0;
    // 协调者编排的瞬态复位：各域自复位后由宿主补齐媒体吸附等跨域依赖
    virtual void ResetTransient(ResetKind kind) = 0;
    // 呈现期有效 DPI：缩放由合成视觉施加，协作者按该比例换算像素
    virtual void SetDpiScale(float scale) = 0;
    virtual unsigned effective_dpi() const = 0;
    // 显示器 DPI：与有效 DPI 区分，呈现缩放期间不随动画变化
    virtual unsigned monitor_dpi() const = 0;
    virtual void SetMonitorDpi(unsigned dpi) = 0;
    // 宿主隐藏收敛后的外部通知：协作者不得在隐藏完成前清理只属于可见期的资源
    virtual void NotifyHidden() = 0;
    // 用户动作不得在界面线程同步执行跨进程调用
    virtual void OpenPathAsync(const std::wstring& path) = 0;
    virtual void CopyEntry(std::uint64_t id) = 0;
    virtual void RequestThumbnail(std::uint64_t id) = 0;

    // 几何与外观：绘制、命中与布局所需的宿主矩形和基类能力
    virtual HWND window_handle() const = 0;
    virtual RECT window_rect() const = 0;
    virtual void ApplyGlassFrame(float inset_dip, float radius_dip, int x, int y, int width,
                                 int height) = 0;
    virtual void ApplyThemeTokens(const ThemeTokens& tokens, bool animate) = 0;
    virtual void ResetMouseTracking() = 0;
    virtual void CancelDeviceRetry() = 0;
    // 图形设备代际：条带栅格缓存按设备失效
    virtual std::uint64_t graphics_generation() const = 0;
    // 拖拽影像绘制所需的图形设备：只暴露绘制能力，不暴露设备生命周期
    virtual Graphics& graphics() = 0;
    virtual CompositorSurface* compositor_surface() = 0;
};

}  // namespace gw
