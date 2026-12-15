#include "ui/taskbar/preview_thumbnail_layer.h"

#include "platform/log.h"
#include "platform/win_util.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

HWND SourceOrNull(HWND source) {
    return source != nullptr && IsWindow(source) ? source : nullptr;
}

}  // namespace

PreviewThumbnailLayer::PreviewThumbnailLayer() {
    RebuildBrush();
}

PreviewThumbnailLayer::~PreviewThumbnailLayer() {
    Destroy();
}

void PreviewThumbnailLayer::SetBackground(const D2D1_COLOR_F& color) {
    // 宿主只是缩略图到达前的防闪底：令牌给出的不透明中性色与玻璃材质同源，
    // 不引入新的硬编码色值，也保证深色与浅色外观下都不会闪出异色底。
    background_ = RGB(static_cast<int>(std::lround(std::clamp(color.r, 0.0f, 1.0f) * 255.0f)),
                      static_cast<int>(std::lround(std::clamp(color.g, 0.0f, 1.0f) * 255.0f)),
                      static_cast<int>(std::lround(std::clamp(color.b, 0.0f, 1.0f) * 255.0f)));
    RebuildBrush();
    for (const auto& host : hosts_) {
        if (host.hwnd != nullptr && host.visible) {
            InvalidateRect(host.hwnd, nullptr, FALSE);
        }
    }
}

void PreviewThumbnailLayer::RebuildBrush() {
    if (brush_ != nullptr) {
        DeleteObject(brush_);
        brush_ = nullptr;
    }
    brush_ = CreateSolidBrush(background_);
}

bool PreviewThumbnailLayer::EnsureClass() {
    if (class_registered_) {
        return true;
    }
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_HREDRAW | CS_VREDRAW;
    window_class.lpfnWndProc = &PreviewThumbnailLayer::HostProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.lpszClassName = kPreviewThumbClass;
    if (RegisterClassExW(&window_class) == 0 &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        Log::Warn("预览缩略图宿主窗口类注册失败");
        return false;
    }
    class_registered_ = true;
    return true;
}

bool PreviewThumbnailLayer::EnsureHost(Host& host) {
    if (host.hwnd != nullptr) {
        return true;
    }
    if (!EnsureClass()) {
        return false;
    }
    // 顶层、工具窗口、置顶、不激活、命中穿透：DWM 缩略图的 destination 必须是
    // 本进程的顶层窗口；TOOLWINDOW 同时让它不进入任务栏与 Alt+Tab。
    host.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE |
                                    WS_EX_TRANSPARENT,
                                kPreviewThumbClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr,
                                nullptr, GetModuleHandleW(nullptr), this);
    if (host.hwnd == nullptr) {
        Log::Warn("预览缩略图宿主窗口创建失败");
        return false;
    }
    return true;
}

LRESULT CALLBACK PreviewThumbnailLayer::HostProc(HWND hwnd,
                                                 UINT message,
                                                 WPARAM wparam,
                                                 LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* layer = reinterpret_cast<PreviewThumbnailLayer*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message) {
        case WM_NCHITTEST:
            // 同线程的下层窗口（玻璃面板）继续接收鼠标，宿主只负责显示
            return HTTRANSPARENT;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_DPICHANGED:
            // 宿主尺寸与位置由预览布局统一换算，绝不采用系统建议矩形，
            // 否则跨屏或 DPI 变化后会与玻璃面板的缩略图井错位。
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            if (layer != nullptr) {
                layer->PaintHost(hwnd);
            } else {
                PAINTSTRUCT paint{};
                BeginPaint(hwnd, &paint);
                EndPaint(hwnd, &paint);
            }
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            break;
        default:
            break;
    }
    (void)wparam;
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

void PreviewThumbnailLayer::PaintHost(HWND hwnd) {
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(hwnd, &paint);
    if (dc != nullptr && brush_ != nullptr) {
        RECT client{};
        GetClientRect(hwnd, &client);
        FillRect(dc, &client, brush_);
    }
    EndPaint(hwnd, &paint);
}

bool PreviewThumbnailLayer::Attach(Host& host, HWND source) {
    if (host.hwnd == nullptr) {
        return false;
    }
    HTHUMBNAIL thumbnail = nullptr;
    const HRESULT hr = DwmRegisterThumbnail(host.hwnd, source, &thumbnail);
    if (FAILED(hr) || thumbnail == nullptr) {
        // 失败源会进入本会话的失败表，后续同步不再重复注册，因此这里只记录一次
        Log::Warn("预览缩略图注册失败: " + WideToUtf8(FormatHResult(hr)));
        return false;
    }
    host.source = source;
    host.thumbnail = thumbnail;
    host.rect = {};
    return true;
}

void PreviewThumbnailLayer::Place(Host& host, const RECT& rect) {
    if (host.hwnd == nullptr) {
        return;
    }
    const int width = std::max(1, static_cast<int>(rect.right - rect.left));
    const int height = std::max(1, static_cast<int>(rect.bottom - rect.top));
    host.rect = rect;
    SetWindowPos(host.hwnd, HWND_TOPMOST, rect.left, rect.top, width, height,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    host.visible = true;
}

bool PreviewThumbnailLayer::ApplyRect(Host& host, const RECT& rect) {
    if (host.hwnd == nullptr || host.thumbnail == nullptr) {
        return false;
    }
    const int width = std::max(1, static_cast<int>(rect.right - rect.left));
    const int height = std::max(1, static_cast<int>(rect.bottom - rect.top));
    const bool moved = host.rect.left != rect.left || host.rect.top != rect.top ||
                       host.rect.right != rect.right || host.rect.bottom != rect.bottom ||
                       !host.visible;
    if (moved) {
        Place(host, rect);
    }
    // 先显示再更新属性：避免在隐藏的目标窗口上更新缩略图后被系统丢弃
    DWM_THUMBNAIL_PROPERTIES props{};
    props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY |
                    DWM_TNP_OPACITY;
    props.rcDestination = RECT{0, 0, width, height};
    props.fVisible = TRUE;
    props.fSourceClientAreaOnly = TRUE;
    props.opacity = 255;
    if (FAILED(DwmUpdateThumbnailProperties(host.thumbnail, &props))) {
        Log::Warn("预览缩略图参数更新失败");
        return false;
    }
    host.visible = true;
    return true;
}

void PreviewThumbnailLayer::Detach(Host& host, bool remember_failure) {
    if (host.thumbnail != nullptr) {
        DwmUnregisterThumbnail(host.thumbnail);
        host.thumbnail = nullptr;
    }
    if (remember_failure && host.source != nullptr) {
        const HWND source = host.source;
        if (std::find(failed_.begin(), failed_.end(), source) == failed_.end() &&
            failed_.size() < 32) {
            failed_.push_back(source);
        }
    }
    host.source = nullptr;
    host.visible = false;
    host.rect = {};
    if (host.hwnd != nullptr) {
        ShowWindow(host.hwnd, SW_HIDE);
    }
}

void PreviewThumbnailLayer::Sync(const std::vector<Request>& requests) {
    BOOL composition = FALSE;
    if (FAILED(DwmIsCompositionEnabled(&composition)) || composition == FALSE) {
        for (auto& host : hosts_) {
            Detach(host, false);
        }
        return;
    }
    for (size_t i = 0; i < hosts_.size(); ++i) {
        Host& host = hosts_[i];
        if (i >= requests.size()) {
            Detach(host, false);
            continue;
        }
        const Request& request = requests[i];
        const HWND source = SourceOrNull(request.source);
        if (source == nullptr) {
            Detach(host, false);
            continue;
        }
        if (std::find(failed_.begin(), failed_.end(), source) != failed_.end()) {
            Detach(host, false);
            continue;
        }
        if (!EnsureHost(host)) {
            continue;
        }
        if (host.source != source || host.thumbnail == nullptr) {
            Detach(host, false);
            if (!EnsureHost(host)) {
                continue;
            }
            // 注册与更新都必须发生在可见的目标窗口上
            Place(host, request.rect);
            if (!Attach(host, source)) {
                Detach(host, true);
                continue;
            }
        }
        if (!ApplyRect(host, request.rect)) {
            Detach(host, true);
        }
    }
}

void PreviewThumbnailLayer::ShowAbove(HWND panel) {
    for (const auto& host : hosts_) {
        if (host.hwnd == nullptr || !host.visible) {
            continue;
        }
        // 显式插到面板之后（即面板之上）：比两次 HWND_TOPMOST 更能表达
        // “宿主紧贴玻璃面板”的确定性层级，两者都在置顶带内。
        SetWindowPos(host.hwnd, panel != nullptr ? panel : HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

bool PreviewThumbnailLayer::Probe() {
    bool changed = false;
    for (auto& host : hosts_) {
        if (host.thumbnail == nullptr) {
            continue;
        }
        const RECT rect = host.rect;
        if (ApplyRect(host, rect)) {
            continue;
        }
        const HWND source = host.source;
        Detach(host, false);
        changed = true;
        if (SourceOrNull(source) == nullptr || !EnsureHost(host)) {
            continue;
        }
        if (!Attach(host, source) || !ApplyRect(host, rect)) {
            Detach(host, true);
        }
    }
    return changed;
}

void PreviewThumbnailLayer::ReleaseAll() {
    for (auto& host : hosts_) {
        Detach(host, false);
    }
    failed_.clear();
}

bool PreviewThumbnailLayer::active(HWND source) const {
    if (source == nullptr) {
        return false;
    }
    for (const auto& host : hosts_) {
        if (host.visible && host.source == source && host.thumbnail != nullptr) {
            return true;
        }
    }
    return false;
}

int PreviewThumbnailLayer::ActiveCount() const {
    int count = 0;
    for (const auto& host : hosts_) {
        if (host.visible && host.thumbnail != nullptr) {
            ++count;
        }
    }
    return count;
}

void PreviewThumbnailLayer::Destroy() {
    ReleaseAll();
    for (auto& host : hosts_) {
        if (host.hwnd != nullptr) {
            DestroyWindow(host.hwnd);
            host.hwnd = nullptr;
        }
    }
    if (brush_ != nullptr) {
        DeleteObject(brush_);
        brush_ = nullptr;
    }
}

}  // namespace gw
