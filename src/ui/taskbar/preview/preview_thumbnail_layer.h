#pragma once

#include "ui/core/theme/theme.h"
#include "ui/taskbar/preview/preview_layout.h"

#include <dwmapi.h>
#include <windows.h>

#include <array>
#include <map>
#include <vector>

namespace gw {

// 实时缩略图承载层：每个可见卡片对应一个顶层迷你窗口，尺寸由 DWM 实际源尺寸
// 等比适配到卡片可用区，绝不拉伸变形。
// 迷你窗口只把 DWM 实时画面叠在自己的中性底面上，鼠标命中全部穿透给同线程的玻璃面板。
// 采用逐卡独立窗口而非单窗口并集，即使窗口形状裁剪缩略图这一行为在未来系统上变化，
// 故障范围也只限于该缩略图本身，不会遮住面板文字或玻璃。
class PreviewThumbnailLayer {
public:
    struct Request {
        HWND source{nullptr};
        // 屏幕像素可用区：缩略图按 DWM 实际比例适配进这块区域并居中
        RECT well{};
    };

    PreviewThumbnailLayer();
    ~PreviewThumbnailLayer();

    PreviewThumbnailLayer(const PreviewThumbnailLayer&) = delete;
    PreviewThumbnailLayer& operator=(const PreviewThumbnailLayer&) = delete;

    void SetBackground(const D2D1_COLOR_F& color);
    // 预先测量各源真实尺寸：注册并 Prime 后查询，宿主保持隐藏，供自适应布局使用
    std::vector<SIZE> Measure(const std::vector<HWND>& sources);
    // 非注册尺寸源：只查询已缓存的最近一次可信尺寸，不建立缩略图关系
    bool KnownSize(HWND source, SIZE* out) const;
    // requests 与可见卡片一一对应；数量减少时多余宿主立即隐藏并注销
    void Sync(const std::vector<Request>& requests);
    // 把可见宿主抬到置顶带最上层，确保缩略图始终盖在玻璃面板之上
    void RaiseHosts();
    // 探活：强制更新一次属性验证关系有效，失败则重建；返回是否发生了隐藏
    bool Probe();
    void ReleaseAll();
    int ActiveCount() const;
    void Destroy();

private:
    struct Host {
        HWND hwnd{nullptr};
        HWND source{nullptr};
        HTHUMBNAIL thumbnail{nullptr};
        RECT well{};
        RECT rect{};
        bool visible{false};
        int failures{0};
    };

    static LRESULT CALLBACK HostProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    bool EnsureClass();
    bool EnsureHost(Host& host);
    bool Attach(Host& host, HWND source);
    // 先提交客户区标志与 1×1 目标：之后查询到的源尺寸才是客户区尺寸
    bool Prime(Host& host);
    // 取可信源尺寸：DWM 查询与客户区交叉校验；最小化窗口不能使用图标占位矩形
    bool SourceSize(Host& host, SIZE* out);
    // 宿主等于卡片画面区，源画面完整铺满该区域（自适应布局保证比例一致）
    bool Apply(Host& host, bool force_update);
    // 先把宿主摆到可用区并显示
    void Place(Host& host, const RECT& rect);
    void Detach(Host& host);
    void NoteFailure(Host& host);
    void PaintHost(HWND hwnd);
    void RebuildBrush();

    std::array<Host, static_cast<std::size_t>(metric::kPreviewMaxVisible)> hosts_{};
    // 每个窗口最近一次可信的画面尺寸：最小化且 DWM 缓存帧不可用时沿用
    std::map<HWND, SIZE> last_sizes_;
    COLORREF background_{RGB(12, 12, 12)};
    HBRUSH brush_{nullptr};
    bool class_registered_{false};
};

}  // namespace gw
