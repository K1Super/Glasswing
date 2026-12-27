#include "ui/taskbar/preview/preview_thumbnail_layer.h"
#include "base/window_classes.h"

#include "base/log.h"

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
    const COLORREF next =
        RGB(static_cast<int>(std::lround(std::clamp(color.r, 0.0f, 1.0f) * 255.0f)),
            static_cast<int>(std::lround(std::clamp(color.g, 0.0f, 1.0f) * 255.0f)),
            static_cast<int>(std::lround(std::clamp(color.b, 0.0f, 1.0f) * 255.0f)));
    // 主题过渡会逐帧下发令牌：底色未变时不重建画刷、不重绘宿主
    if (next == background_ && brush_ != nullptr) {
        return;
    }
    background_ = next;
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
    if (FAILED(DwmRegisterThumbnail(host.hwnd, source, &thumbnail)) || thumbnail == nullptr) {
        return false;
    }
    host.source = source;
    host.thumbnail = thumbnail;
    host.rect = {};
    host.visible = false;
    return true;
}

bool PreviewThumbnailLayer::Prime(Host& host) {
    if (host.thumbnail == nullptr) {
        return false;
    }
    // 必须先提交一次客户区标志：在此之前 DwmQueryThumbnailSourceSize 返回的是
    // 默认带边框的帧尺寸，按它适配会让缩略图首帧被压扁。
    DWM_THUMBNAIL_PROPERTIES props{};
    props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_SOURCECLIENTAREAONLY |
                    DWM_TNP_OPACITY;
    props.rcDestination = RECT{0, 0, 1, 1};
    props.fVisible = TRUE;
    props.fSourceClientAreaOnly = TRUE;
    props.opacity = 255;
    return SUCCEEDED(DwmUpdateThumbnailProperties(host.thumbnail, &props));
}

bool PreviewThumbnailLayer::SourceSize(Host& host, SIZE* out) {
    if (host.thumbnail == nullptr || out == nullptr || host.source == nullptr) {
        return false;
    }
    const bool iconic = IsIconic(host.source) != FALSE;
    SIZE query{};
    bool has_query = SUCCEEDED(DwmQueryThumbnailSourceSize(host.thumbnail, &query)) &&
                     query.cx > 0 && query.cy > 0;
    if (has_query && iconic && IsIconicPlaceholderSize(query)) {
        // DWM 对部分最小化窗口返回图标占位尺寸，不能作为画面比例
        has_query = false;
    }
    RECT client{};
    bool has_client = GetClientRect(host.source, &client) != FALSE &&
                      client.right > client.left && client.bottom > client.top;
    int client_width = 0;
    int client_height = 0;
    if (has_client) {
        client_width = static_cast<int>(client.right - client.left);
        client_height = static_cast<int>(client.bottom - client.top);
        if (iconic && IsIconicPlaceholderSize(SIZE{client_width, client_height})) {
            has_client = false;
        }
    }
    if (has_client && has_query) {
        // 查询值应与客户区一致；不一致说明源尚未合成过（系统会给伪值），
        // 此时客户区更可信，等下一次高频重适配再回到查询值。
        const int tolerance_x = std::max(2, client_width / 50);
        const int tolerance_y = std::max(2, client_height / 50);
        if (std::abs(static_cast<int>(query.cx) - client_width) <= tolerance_x &&
            std::abs(static_cast<int>(query.cy) - client_height) <= tolerance_y) {
            *out = query;
        } else {
            *out = SIZE{client_width, client_height};
        }
        last_sizes_[host.source] = *out;
        return true;
    }
    if (has_client) {
        *out = SIZE{client_width, client_height};
        last_sizes_[host.source] = *out;
        return true;
    }
    if (has_query) {
        // 最小化窗口的客户区通常为 0，这里的查询值是 DWM 缓存的最后一帧尺寸
        *out = query;
        last_sizes_[host.source] = *out;
        return true;
    }
    if (iconic) {
        // 最小化且没有可信缓存帧：绝不能使用 GetWindowRect 的图标占位矩形，
        // 否则会把面板压成一条扁平横带。沿用最近一次真实画面尺寸，没有则回退 16:9。
        const auto cached = last_sizes_.find(host.source);
        if (cached != last_sizes_.end() && cached->second.cx > 0 && cached->second.cy > 0) {
            *out = cached->second;
            return true;
        }
        return false;
    }
    RECT window{};
    if (GetWindowRect(host.source, &window) != FALSE && window.right > window.left &&
        window.bottom > window.top) {
        *out = SIZE{window.right - window.left, window.bottom - window.top};
        last_sizes_[host.source] = *out;
        return true;
    }
    return false;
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
    // 画面亮度可能从 0 起步：宿主显示后必须在本次消息内把底色同步刷成材质色，
    // 否则合成器会先看到一层尚未绘制的宿主表面
    UpdateWindow(host.hwnd);
    host.visible = true;
}

bool PreviewThumbnailLayer::Apply(Host& host, bool force_update) {
    if (host.hwnd == nullptr || host.thumbnail == nullptr) {
        return false;
    }
    const int width = std::max(1, static_cast<int>(host.well.right - host.well.left));
    const int height = std::max(1, static_cast<int>(host.well.bottom - host.well.top));
    const bool moved = !host.visible || host.rect.left != host.well.left ||
                       host.rect.top != host.well.top || host.rect.right != host.well.right ||
                       host.rect.bottom != host.well.bottom;
    if (!moved && !force_update) {
        return true;
    }
    // 宿主可用区已按源真实比例生成：完整源画面正好填满该区域，不裁剪、不拉伸。
    // 目标矩形、可见性与亮度必须先于宿主显示提交：宿主第一次上屏时画面已经就位，
    // 不会先露出尚未绘制的表面或底色。
    DWM_THUMBNAIL_PROPERTIES props{};
    props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE |
                    DWM_TNP_SOURCECLIENTAREAONLY | DWM_TNP_OPACITY;
    props.rcDestination = RECT{0, 0, width, height};
    props.fVisible = TRUE;
    props.fSourceClientAreaOnly = TRUE;
    props.opacity = 255;
    if (FAILED(DwmUpdateThumbnailProperties(host.thumbnail, &props))) {
        Log::Warn("预览缩略图参数更新失败");
        return false;
    }
    if (moved) {
        Place(host, host.well);
    }
    host.visible = true;
    return true;
}

void PreviewThumbnailLayer::Detach(Host& host) {
    if (host.thumbnail != nullptr) {
        DwmUnregisterThumbnail(host.thumbnail);
        host.thumbnail = nullptr;
    }
    host.source = nullptr;
    host.visible = false;
    host.rect = {};
    if (host.hwnd != nullptr) {
        ShowWindow(host.hwnd, SW_HIDE);
    }
}

void PreviewThumbnailLayer::NoteFailure(Host& host) {
    ++host.failures;
    // 同一宿主只记录第一次失败：瞬时失败后仍会重试，不再整场拉黑
    if (host.failures == 1) {
        Log::Warn("预览缩略图暂不可用，稍后重试");
    }
    Detach(host);
}

std::vector<SIZE> PreviewThumbnailLayer::Measure(const std::vector<HWND>& sources) {
    std::vector<SIZE> sizes(sources.size());
    BOOL composition = FALSE;
    if (FAILED(DwmIsCompositionEnabled(&composition)) || composition == FALSE) {
        for (auto& host : hosts_) {
            Detach(host);
        }
        return sizes;
    }
    const size_t limit = std::min(sources.size(), hosts_.size());
    for (size_t i = 0; i < limit; ++i) {
        const HWND source = SourceOrNull(sources[i]);
        if (source == nullptr) {
            Detach(hosts_[i]);
            continue;
        }
        Host& host = hosts_[i];
        if (host.source != source) {
            Detach(host);
        }
        if (host.thumbnail == nullptr) {
            if (!EnsureHost(host) || !Attach(host, source) || !Prime(host)) {
                NoteFailure(host);
                continue;
            }
        }
        SIZE size{};
        if (SourceSize(host, &size)) {
            sizes[i] = size;
        } else {
            NoteFailure(host);
        }
    }
    for (size_t i = limit; i < hosts_.size(); ++i) {
        Detach(hosts_[i]);
    }
    return sizes;
}

bool PreviewThumbnailLayer::KnownSize(HWND source, SIZE* out) const {
    if (source == nullptr || out == nullptr) {
        return false;
    }
    const auto found = last_sizes_.find(source);
    if (found == last_sizes_.end() || found->second.cx <= 0 || found->second.cy <= 0) {
        return false;
    }
    *out = found->second;
    return true;
}

void PreviewThumbnailLayer::Sync(const std::vector<Request>& requests) {
    BOOL composition = FALSE;
    if (FAILED(DwmIsCompositionEnabled(&composition)) || composition == FALSE) {
        for (auto& host : hosts_) {
            Detach(host);
        }
        return;
    }
    std::array<bool, static_cast<std::size_t>(metric::kPreviewMaxVisible)> used{};
    for (const auto& request : requests) {
        const HWND source = SourceOrNull(request.source);
        if (source == nullptr) {
            continue;
        }
        Host* host = nullptr;
        // 先按窗口句柄复用已有关系：某个源被跳过时不会让后面的宿主整体重注册
        for (size_t i = 0; i < hosts_.size(); ++i) {
            if (!used[i] && hosts_[i].thumbnail != nullptr && hosts_[i].source == source) {
                host = &hosts_[i];
                used[i] = true;
                break;
            }
        }
        if (host == nullptr) {
            for (size_t i = 0; i < hosts_.size(); ++i) {
                if (!used[i] && hosts_[i].hwnd == nullptr) {
                    host = &hosts_[i];
                    used[i] = true;
                    break;
                }
            }
        }
        if (host == nullptr) {
            for (size_t i = 0; i < hosts_.size(); ++i) {
                if (!used[i]) {
                    Detach(hosts_[i]);
                    host = &hosts_[i];
                    used[i] = true;
                    break;
                }
            }
        }
        if (host == nullptr) {
            continue;
        }
        host->well = request.well;
        if (host->source != source || host->thumbnail == nullptr) {
            Detach(*host);
            host->failures = 0;
            if (!EnsureHost(*host) || !Attach(*host, source) || !Prime(*host)) {
                NoteFailure(*host);
                continue;
            }
        }
        if (!Apply(*host, true)) {
            NoteFailure(*host);
            continue;
        }
        host->failures = 0;
    }
    for (size_t i = 0; i < hosts_.size(); ++i) {
        if (!used[i]) {
            Detach(hosts_[i]);
        }
    }
}

void PreviewThumbnailLayer::RaiseHosts() {
    for (const auto& host : hosts_) {
        if (host.hwnd == nullptr || !host.visible) {
            continue;
        }
        // SetWindowPos 的 hWndInsertAfter 表示“位于被定位窗口之前”的窗口，
        // 传面板句柄会把宿主压到面板下方；磨砂/自适应的高遮盖材质就会盖住画面。
        // 宿主必须直接抬到置顶带最上层，透明玻璃主题只是让这个错误不易察觉。
        SetWindowPos(host.hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

bool PreviewThumbnailLayer::Probe() {
    bool changed = false;
    for (auto& host : hosts_) {
        if (host.thumbnail == nullptr) {
            continue;
        }
        const RECT before = host.rect;
        if (Apply(host, true)) {
            host.failures = 0;
            if (EqualRect(&before, &host.rect) == FALSE) {
                changed = true;
            }
            continue;
        }
        const HWND source = host.source;
        const RECT well = host.well;
        Detach(host);
        changed = true;
        if (SourceOrNull(source) == nullptr || !EnsureHost(host)) {
            continue;
        }
        host.well = well;
        if (!Attach(host, source) || !Prime(host) || !Apply(host, true)) {
            NoteFailure(host);
        } else {
            host.failures = 0;
        }
    }
    return changed;
}

void PreviewThumbnailLayer::ReleaseAll() {
    for (auto& host : hosts_) {
        Detach(host);
    }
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
    last_sizes_.clear();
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
