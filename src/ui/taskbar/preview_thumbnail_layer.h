#pragma once

#include "ui/core/theme.h"

#include <dwmapi.h>
#include <windows.h>

#include <array>
#include <vector>

namespace gw {

// 实时缩略图承载层：每个可见卡片对应一个尺寸与缩略图矩形完全一致的顶层迷你窗口。
// 迷你窗口只把 DWM 实时画面叠在自己的中性底面上，鼠标命中全部穿透给同线程的玻璃面板。
// 采用逐卡独立窗口而非单窗口并集，即使窗口形状裁剪缩略图这一行为在未来系统上变化，
// 故障范围也只限于该缩略图本身，不会遮住面板文字或玻璃。
class PreviewThumbnailLayer {
public:
    struct Request {
        HWND source{nullptr};
        // 屏幕像素矩形，由预览布局按同一 DIP→像素入口换算
        RECT rect{};
    };

    PreviewThumbnailLayer();
    ~PreviewThumbnailLayer();

    PreviewThumbnailLayer(const PreviewThumbnailLayer&) = delete;
    PreviewThumbnailLayer& operator=(const PreviewThumbnailLayer&) = delete;

    void SetBackground(const D2D1_COLOR_F& color);
    // requests 与可见卡片一一对应；数量减少时多余宿主立即隐藏并注销
    void Sync(const std::vector<Request>& requests);
    // 玻璃面板完成淡入后把宿主压到其上方
    void ShowAbove(HWND panel);
    // 探活：同参数更新失败即注销并按当前源重建一次；失败时宿主隐藏，由面板补占位。
    // 返回是否发生了隐藏，调用方据此决定是否需要重绘面板。
    bool Probe();
    void ReleaseAll();
    bool active(HWND source) const;
    int ActiveCount() const;
    void Destroy();

private:
    struct Host {
        HWND hwnd{nullptr};
        HWND source{nullptr};
        HTHUMBNAIL thumbnail{nullptr};
        RECT rect{};
        bool visible{false};
    };

    static LRESULT CALLBACK HostProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    bool EnsureClass();
    bool EnsureHost(Host& host);
    bool Attach(Host& host, HWND source);
    // 先把宿主摆到目标矩形并显示；注册与属性更新都发生在可见目标窗口上
    void Place(Host& host, const RECT& rect);
    bool ApplyRect(Host& host, const RECT& rect);
    void Detach(Host& host, bool remember_failure);
    void PaintHost(HWND hwnd);
    void RebuildBrush();

    std::array<Host, static_cast<std::size_t>(metric::kPreviewMaxVisible)> hosts_{};
    std::vector<HWND> failed_;
    COLORREF background_{RGB(12, 12, 12)};
    HBRUSH brush_{nullptr};
    bool class_registered_{false};
};

}  // namespace gw
