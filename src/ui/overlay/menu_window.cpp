#include "ui/core/window/input_policy.h"
#include "ui/overlay/menu_window.h"
#include "base/window_classes.h"

#include "base/win_util.h"
#include "ui/core/render/painter.h"
#include "ui/overlay/overlay_placement.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

constexpr float kHeaderHeight = 30.0f;
constexpr float kItemHeight = 32.0f;
constexpr float kSeparatorHeight = 9.0f;
constexpr float kPad = 6.0f;
// 标题行与选项行共用同一文字内缩，保证左边缘严格对齐
constexpr float kTextInset = 12.0f;

bool PointIn(const RectF& rect, float x, float y) {
    return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
}

float ContentHeight(const std::vector<MenuItem>& items) {
    float height = kPad * 2.0f;
    for (const auto& item : items) {
        switch (item.kind) {
            case MenuItem::Kind::Header:
                height += kHeaderHeight;
                break;
            case MenuItem::Kind::Separator:
                height += kSeparatorHeight;
                break;
            case MenuItem::Kind::Item:
                height += kItemHeight;
                break;
        }
    }
    return height;
}

}  // namespace

MenuWindow::MenuWindow(Graphics& graphics, ThemeKind kind, Tone system_tone)
    : CompositedWindow(graphics, kMenuClass,
                       ResolveSystemTheme(kind, system_tone, SurfaceRole::Menu)) {
    palette_ = MakeWindowPalette(theme_tokens());
}

bool MenuWindow::CreateInstance() {
    // 菜单需要键盘焦点才能支持方向键与回车：不再使用 NOACTIVATE
    if (!Create(0, 0, 1, 1, WS_EX_TOOLWINDOW | WS_EX_TOPMOST)) {
        return false;
    }
    SetGlassFrameInset(metric::kWindowPad, metric::kMenuRadius);
    return true;
}

void MenuWindow::OnThemeApplied(const ThemeTokens& tokens) {
    palette_ = MakeWindowPalette(tokens);
}

MenuWindow::~MenuWindow() {
    // 析构即释放键盘让行：避免全局钩子继续认为菜单持有焦点
    input::g_menu_open.store(false, std::memory_order_relaxed);
}

void MenuWindow::Open(POINT anchor_screen, std::vector<MenuItem> items,
                      std::function<void(int)> on_select, MenuPlacement placement,
                      std::function<std::vector<MenuItem>()> rebuild) {
    if (items.empty()) {
        return;
    }
    items_ = std::move(items);
    on_select_ = std::move(on_select);
    rebuild_ = std::move(rebuild);
    hover_row_ = -1;
    pressed_row_ = -1;
    closing_ = false;
    height_dip_ = ContentHeight(items_);
    RebuildRows();

    anchor_screen_ = anchor_screen;
    placement_ = placement;
    PlaceFloating();
    open_ = true;
    // 菜单取得焦点期间全局钩子放行导航键：方向键与回车由窗口消息处理
    input::g_menu_open.store(true, std::memory_order_relaxed);
    if (AnimationsEnabled()) {
        Show(MakeRevealRequest(anchor_screen_, 0.62f, true, 0.16f));
    } else {
        Show(MakeRevealRequest(anchor_screen_, 1.0f, false, 0.12f));
    }
    // 激活并取得焦点：方向键、回车与 Esc 直接由窗口消息驱动，不再轮询按键状态
    SetForegroundWindow(hwnd());
    SetFocus(hwnd());
}

void MenuWindow::Close() {
    if (!open_) {
        return;
    }
    open_ = false;
    // 关闭即释放重建供应方：避免已销毁调用方被语言切换触达
    rebuild_ = nullptr;
    input::g_menu_open.store(false, std::memory_order_relaxed);
    closing_ = true;
    Exit(MakeExitRequest(MotionKind::Reveal));
    closing_ = false;
}

void MenuWindow::OnLanguageChanged() {
    // 打开期间切换语言：按供应方重建条目并按新文案重测宽度，不打断菜单交互
    if (open_ && rebuild_) {
        std::vector<MenuItem> rebuilt = rebuild_();
        if (!rebuilt.empty()) {
            items_ = std::move(rebuilt);
            hover_row_ = -1;
            pressed_row_ = -1;
            height_dip_ = ContentHeight(items_);
            RebuildRows();
            PlaceFloating();
        }
    }
    CompositedWindow::OnLanguageChanged();
}

std::vector<a11y::Node> MenuWindow::AccessibilityItems() const {
    std::vector<a11y::Node> nodes;
    for (const MenuItem& item : items_) {
        switch (item.kind) {
            case MenuItem::Kind::Separator:
                continue;
            case MenuItem::Kind::Header: {
                a11y::Node header;
                header.name = item.label;
                header.role = a11y::Role::Text;
                header.focusable = false;
                nodes.push_back(std::move(header));
                break;
            }
            case MenuItem::Kind::Item:
                nodes.push_back(a11y::MakeMenuItemNode(item.label));
                break;
        }
    }
    return nodes;
}

void MenuWindow::PlaceFloating() {
    HMONITOR monitor = MonitorAtPoint(anchor_screen_);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    RECT work{};
    if (GetMonitorInfoW(monitor, &info)) {
        work = info.rcWork;
    } else {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    }
    const float dpi_scale = static_cast<float>(GetMonitorDpi(monitor)) / 96.0f;
    const int width_px =
        static_cast<int>(std::lround((metric::kMenuWidth + metric::kWindowPad * 2.0f) *
                                     dpi_scale));
    const int height_px =
        static_cast<int>(std::lround((height_dip_ + metric::kWindowPad * 2.0f) * dpi_scale));
    const RECT anchor{anchor_screen_.x, anchor_screen_.y, anchor_screen_.x, anchor_screen_.y};
    const OverlayAnchorMode mode = placement_ == MenuPlacement::AtAnchor
                                       ? OverlayAnchorMode::AtAnchor
                                       : OverlayAnchorMode::AboveAnchor;
    const RECT rect =
        PlaceOverlay(anchor, width_px, height_px, work,
                     static_cast<int>(std::lround(8.0f * dpi_scale)), mode);
    SetGlassFrameInset(metric::kWindowPad, metric::kMenuRadius, rect.left, rect.top,
                       rect.right - rect.left, rect.bottom - rect.top);
}

void MenuWindow::OnDpiChanged(unsigned dpi) {
    (void)dpi;
    if (!open_) {
        return;
    }
    // DPI 变化后按新缩放重算尺寸与位置，并重新夹取到当前工作区，避免越界
    PlaceFloating();
    Refresh();
}

void MenuWindow::OnDisplayChange() {
    if (!open_) {
        return;
    }
    // 显示器拓扑或工作区变化：同一锚点重新解析显示器并夹取
    PlaceFloating();
    Refresh();
}

void MenuWindow::RebuildRows() {
    rows_.clear();
    float y = metric::kWindowPad + kPad;
    for (size_t i = 0; i < items_.size(); ++i) {
        const MenuItem& item = items_[i];
        float height = kItemHeight;
        if (item.kind == MenuItem::Kind::Header) {
            height = kHeaderHeight;
        } else if (item.kind == MenuItem::Kind::Separator) {
            height = kSeparatorHeight;
        }
        Row row;
        row.rect = {metric::kWindowPad + kPad, y,
                    metric::kWindowPad + metric::kMenuWidth - kPad, y + height};
        row.item_index = static_cast<int>(i);
        rows_.push_back(row);
        y += height;
    }
}

int MenuWindow::HitRow(POINT point) const {
    const float x = static_cast<float>(point.x) * 96.0f / static_cast<float>(dpi());
    const float y = static_cast<float>(point.y) * 96.0f / static_cast<float>(dpi());
    for (size_t i = 0; i < rows_.size(); ++i) {
        const Row& row = rows_[i];
        if (row.item_index < 0 || items_[static_cast<size_t>(row.item_index)].kind !=
                                      MenuItem::Kind::Item) {
            continue;
        }
        if (x >= row.rect.left && x <= row.rect.right && y >= row.rect.top &&
            y <= row.rect.bottom) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool MenuWindow::HitTest(POINT client) const {
    if (!open_) {
        return false;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    const float width = static_cast<float>(final_rect().right - final_rect().left) * 96.0f / unit;
    const float height = static_cast<float>(final_rect().bottom - final_rect().top) * 96.0f / unit;
    const RectF content{metric::kWindowPad, metric::kWindowPad, width - metric::kWindowPad,
                        height - metric::kWindowPad};
    return RoundedRectContains(content, metric::kMenuRadius, x, y);
}

bool MenuWindow::IsInteractive(POINT client) const {
    return HitTest(client) && HitRow(client) >= 0;
}

void MenuWindow::Draw(Painter& painter, float width_dip, float height_dip) {
    const RectF content{metric::kWindowPad, metric::kWindowPad,
                        width_dip - metric::kWindowPad, height_dip - metric::kWindowPad};
    painter.FillRounded(content, metric::kMenuRadius, palette_.glass_overlay);
    if (palette_.grain_alpha > 0.0f) {
        painter.FillGrain(content, metric::kMenuRadius, palette_.grain_color,
                          palette_.grain_alpha);
    }
    if (palette_.rim_glow.a > 0.0005f) {
        painter.DrawGlassRim(content, metric::kMenuRadius, palette_.rim_glow);
    }
    painter.DrawRoundedHairline(content, metric::kMenuRadius, palette_.glass_border);
    if (palette_.inner_shade.a > 0.0f) {
        painter.DrawLine(content.left + metric::kMenuRadius, content.bottom - 0.5f,
                         content.right - metric::kMenuRadius, content.bottom - 0.5f,
                         palette_.inner_shade, 1.0f);
    }

    for (const auto& row : rows_) {
        if (row.item_index < 0) {
            continue;
        }
        const MenuItem& item = items_[static_cast<size_t>(row.item_index)];
        if (item.kind == MenuItem::Kind::Header) {
            RectF text_rect = row.rect;
            text_rect.left += kTextInset;
            text_rect.top += 4.0f;
            painter.DrawText(item.label, TextStyle::CaptionStrong, palette_.text_tertiary,
                             text_rect, DWRITE_TEXT_ALIGNMENT_LEADING,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            continue;
        }
        if (item.kind == MenuItem::Kind::Separator) {
            painter.DrawLine(row.rect.left + 4.0f, row.rect.top + row.rect.height() * 0.5f,
                             row.rect.right - 4.0f, row.rect.top + row.rect.height() * 0.5f,
                             palette_.glass_border, 1.0f);
            continue;
        }
        const int row_index = static_cast<int>(&row - rows_.data());
        if (row_index == hover_row_ || row_index == pressed_row_) {
            painter.FillGlassChip(row.rect, 8.0f,
                                  row_index == pressed_row_ ? palette_.pressed : palette_.hover,
                                  palette_.chip);
        }
        RectF text_rect = row.rect;
        text_rect.left += kTextInset;
        text_rect.right -= kTextInset;
        painter.DrawText(item.label, TextStyle::Body,
                         item.destructive ? palette_.danger : palette_.text_primary,
                         text_rect, DWRITE_TEXT_ALIGNMENT_LEADING,
                         DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }
}

void MenuWindow::OnLeftButtonDown(POINT point) {
    if (!open_) {
        return;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const float width = static_cast<float>(final_rect().right - final_rect().left) * 96.0f / unit;
    const float height = static_cast<float>(final_rect().bottom - final_rect().top) * 96.0f / unit;
    const RectF content{metric::kWindowPad, metric::kWindowPad, width - metric::kWindowPad,
                        height - metric::kWindowPad};
    if (!(x >= content.left && x <= content.right && y >= content.top && y <= content.bottom)) {
        Close();
        return;
    }
    pressed_row_ = HitRow(point);
    Refresh();
}

bool MenuWindow::OnLeftButtonUp(POINT point) {
    if (!open_) {
        return false;
    }
    const int row = HitRow(point);
    const int pressed = pressed_row_;
    pressed_row_ = -1;
    if (row >= 0 && row == pressed) {
        // 与键盘回车共用同一激活路径：不可逆动作先就地确认，再次激活才执行
        ActivateRow(row);
        return true;
    }
    Refresh();
    return true;
}

void MenuWindow::OnRightButtonDown(POINT point) {
    if (!open_) {
        return;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const float width = static_cast<float>(final_rect().right - final_rect().left) * 96.0f / unit;
    const float height = static_cast<float>(final_rect().bottom - final_rect().top) * 96.0f / unit;
    const RectF content{metric::kWindowPad, metric::kWindowPad, width - metric::kWindowPad,
                        height - metric::kWindowPad};
    if (!PointIn(content, x, y)) {
        Close();
    }
}

void MenuWindow::OnMouseMove(POINT point) {
    if (!open_) {
        return;
    }
    const int row = HitRow(point);
    if (row != hover_row_) {
        hover_row_ = row;
        Refresh();
    }
}

void MenuWindow::OnMouseLeave() {
    if (hover_row_ >= 0) {
        hover_row_ = -1;
        Refresh();
    }
}

void MenuWindow::MoveHover(int delta) {
    if (rows_.empty()) {
        return;
    }
    int index = hover_row_;
    if (index < 0) {
        index = delta > 0 ? -1 : static_cast<int>(rows_.size());
    }
    for (int step = 0; step < static_cast<int>(rows_.size()); ++step) {
        index += delta;
        if (index < 0 || index >= static_cast<int>(rows_.size())) {
            return;
        }
        const Row& row = rows_[static_cast<size_t>(index)];
        if (row.item_index >= 0 &&
            items_[static_cast<size_t>(row.item_index)].kind == MenuItem::Kind::Item) {
            if (hover_row_ != index) {
                hover_row_ = index;
                Refresh();
            }
            return;
        }
    }
}

void MenuWindow::ActivateHovered() {
    ActivateRow(hover_row_);
}

void MenuWindow::ActivateRow(int row) {
    if (row < 0 || row >= static_cast<int>(rows_.size())) {
        return;
    }
    const int item_index = rows_[static_cast<size_t>(row)].item_index;
    if (item_index < 0 || item_index >= static_cast<int>(items_.size())) {
        return;
    }
    MenuItem& item = items_[static_cast<size_t>(item_index)];
    if (item.kind != MenuItem::Kind::Item) {
        return;
    }
    if (DecideMenuItemActivation(item.requires_confirmation, item.confirmed) ==
        MenuItemActivation::ArmConfirmation) {
        // 不可逆动作先就地确认：菜单保持打开，同一项变为确认文案，
        // 再次激活（鼠标或回车）才执行；Esc、失焦或点击外部关闭即视为放弃
        item.confirmed = true;
        if (!item.confirm_label.empty()) {
            item.label = item.confirm_label;
        }
        RebuildRows();
        Refresh();
        return;
    }
    const int command = item.command;
    auto callback = on_select_;
    Close();
    if (callback) {
        callback(command);
    }
}

bool MenuWindow::OnMessage(UINT message, WPARAM wparam, LPARAM, LRESULT& result) {
    if (!open_) {
        return false;
    }
    if (message == WM_ACTIVATE) {
        // 焦点被其他窗口夺走即关闭：点击外部、切换应用都会通过该消息驱动
        if (LOWORD(wparam) == WA_INACTIVE && !closing_) {
            Close();
        }
        return true;
    }
    if (message == WM_KEYDOWN) {
        switch (wparam) {
            case VK_ESCAPE:
                Close();
                return true;
            case VK_UP:
                MoveHover(-1);
                return true;
            case VK_DOWN:
                MoveHover(1);
                return true;
            case VK_RETURN:
                ActivateHovered();
                return true;
            default:
                break;
        }
    }
    result = 0;
    return false;
}

void MenuWindow::OnCaptureChanged() {
    if (open_ && !closing_) {
        Close();
    }
}

void MenuWindow::OnRevealEnded() {
    items_.clear();
    rows_.clear();
    on_select_ = nullptr;
}

}  // namespace gw
