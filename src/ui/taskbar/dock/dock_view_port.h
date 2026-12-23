#pragma once

// 任务栏视图端口：协作者查询指针状态、驱动帧与几何的唯一宿主能力。
// 由 DockWindow 私有继承实现；协作者不得持有窗口指针。
#include "ui/core/window/presence_controller.h"
#include "ui/taskbar/dock/dock_layout.h"

#include <windows.h>

#include <string>

namespace gw {

struct DockPointerState {
    float x{0.0f};
    float y{0.0f};
    bool inside{false};
};

class DockViewPort {
public:
    virtual ~DockViewPort() = default;

    virtual DockPointerState pointer_state() const = 0;
    virtual bool hovered_brand() const = 0;
    // 手势查询：按下与拖拽的稳定键用于模型重建后的重映射
    virtual const std::wstring& pressed_key() const = 0;
    virtual bool dragging() const = 0;
    virtual const std::wstring& drag_key() const = 0;

    virtual void RequestFrames() = 0;
    virtual void StopFrames() = 0;
    virtual void Invalidate() = 0;
    virtual void ApplyGeometry() = 0;
    virtual void ShowFromHost(const ShowRequest& request) = 0;
    virtual void HideFromHost(const ExitSpec& exit) = 0;
    virtual void OpenPathAsync(const std::wstring& path) = 0;
    // 协作者绘制与命中所需的宿主矩形与 DPI
    virtual RECT window_rect() const = 0;
    virtual HWND window_handle() const = 0;
    // 有效 DPI：与基类旧访问器区分命名，避免遮蔽公开面
    virtual float effective_dpi() const = 0;
    virtual float dpi_scale() const = 0;
    // 布局与模型查询：由协调者持有唯一事实源，协作者只读
    virtual float max_width_dip() const = 0;
    virtual const DockApp* app_at(int model_index) const = 0;
    virtual int find_model_index_by_key(const std::wstring& key) const = 0;
    virtual int pinned_index_of(int model_index) const = 0;
    virtual RECT icon_screen_rect(const DockCell& cell) const = 0;
    // 协调者动作：前台激活刷新、悬停重解析与桌面层定位
    virtual void apply_foreground_active() = 0;
    virtual void refresh_hover_from_cursor() = 0;
    virtual void send_to_desktop_layer() = 0;
};

}  // namespace gw
