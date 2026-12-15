#include "ui/taskbar/dock_window.h"

#include "ui/core/frame_clock.h"
#include "ui/core/geometry.h"
#include "ui/core/painter.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

D2D1_COLOR_F ScaleAlpha(const D2D1_COLOR_F& color, float factor) {
    return D2D1::ColorF(color.r, color.g, color.b,
                        std::clamp(color.a * factor, 0.0f, 1.0f));
}

RectF ShiftedRect(const RectF& rect, float dx, float dy) {
    return {rect.left + dx, rect.top + dy, rect.right + dx, rect.bottom + dy};
}

}  // namespace

bool DockWindow::HitTest(POINT client) const {
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    const float width = static_cast<float>(final_rect().right - final_rect().left) * 96.0f / unit;
    const float height = static_cast<float>(final_rect().bottom - final_rect().top) * 96.0f / unit;
    const RectF content{metric::kWindowPad, metric::kWindowPad, width - metric::kWindowPad,
                        height - metric::kWindowPad};
    return RoundedRectContains(content, metric::kDockRadius, x, y);
}

bool DockWindow::IsInteractive(POINT client) const {
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    return HitDockBrand(layout_, x, y) || HitDockCell(layout_, x, y) >= 0;
}

void DockWindow::Draw(Painter& painter, float width_dip, float height_dip) {
    DrawGlass(painter, width_dip, height_dip);
    DrawBrand(painter);
    DrawEmptyHint(painter);
    DrawCells(painter);
    DrawDropIndicator(painter);
    DrawFloatingIcon(painter);
}

void DockWindow::DrawGlass(Painter& painter, float width_dip, float height_dip) {
    const RectF content{metric::kWindowPad, metric::kWindowPad,
                        std::max(metric::kWindowPad, width_dip - metric::kWindowPad),
                        std::max(metric::kWindowPad, height_dip - metric::kWindowPad)};
    // 与任务栏、灵动岛共用的透明玻璃：不铺底色，只保留发丝边与顶部受光面，
    // 桌面内容直接透出，整个任务栏不携带任何颜色或灰纱。
    painter.FillRounded(content, metric::kDockRadius, palette_.glass);
    const bool drop_highlight = external_drag_ && external_acceptable_;
    painter.DrawRoundedHairline(
        content, metric::kDockRadius,
        drop_highlight ? ScaleAlpha(palette_.text_primary, 0.34f) : palette_.glass_border);
    painter.DrawLine(content.left + metric::kDockRadius, content.top + 0.5f,
                     content.right - metric::kDockRadius, content.top + 0.5f,
                     palette_.glass_top_hairline, 1.0f);
}

void DockWindow::DrawBrand(Painter& painter) {
    // 品牌区只展示徽记，不绘制悬停/选中底色；交互反馈全部由振翅动效承担。
    painter.DrawLogo(layout_.brand.left + 8.0f, layout_.brand.top + 8.0f, 24.0f, 1.0f,
                     logo_motion_.energy());
}

void DockWindow::DrawEmptyHint(Painter& painter) {
    if (!model_.empty()) {
        return;
    }
    const RectF hint = layout_.hint;
    RectF first{hint.left, hint.top, hint.right, hint.top + 20.0f};
    RectF second{hint.left, hint.top + 22.0f, hint.right, hint.bottom};
    painter.DrawText(L"将应用拖到这里固定", TextStyle::BodyStrong, palette_.text_secondary,
                     first, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_FAR);
    painter.DrawText(L"拖动图标或快捷方式即可添加", TextStyle::Micro, palette_.text_tertiary,
                     second, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
}

void DockWindow::DrawCells(Painter& painter) {
    for (size_t i = 0; i < layout_.cells.size() && i < model_.apps.size(); ++i) {
        const DockCell& cell = layout_.cells[i];
        const DockApp& app = model_.apps[i];
        const float shift = i < shifts_.size() ? shifts_[i] : 0.0f;
        if (dragging_ && static_cast<int>(i) == drag_model_) {
            continue;
        }
        const float center_x = (cell.cell.left + cell.cell.right) * 0.5f + shift;
        // 无背景选中：悬浮反馈完全由图标本体的弹簧放大与上浮承担，
        // 倍率来自整排距离衰减，图标之间像水面一样连续传递。
        const float scale = i < magnify_.size() ? magnify_[i] : 1.0f;
        const float base_icon = std::max(1.0f, cell.icon.height());
        const float icon_size = base_icon * scale;
        float icon_bottom = cell.icon.bottom - (scale - 1.0f) * base_icon * 0.38f;
        if (launch_animating_ && launch_model_ == static_cast<int>(i)) {
            const float progress = std::clamp(
                static_cast<float>((AnimationClockSeconds() - launch_started_) / 0.45), 0.0f,
                1.0f);
            icon_bottom -= std::sin(progress * 3.14159265f) * 5.0f;
        }
        RectF icon_rect{center_x - icon_size * 0.5f, icon_bottom - icon_size,
                        center_x + icon_size * 0.5f, icon_bottom};
        DrawAppIcon(painter, app, icon_rect, 1.0f);

        if (app.running) {
            // 原生式运行指示：运行中为 6×2.5 短胶囊，前台激活或悬停时平滑生长到
            // 16×2.5 并提亮；两端取半高圆角，任何宽度下都是圆头，不出现直角端。
            const float level = i < indicator_.size()
                                    ? std::clamp(indicator_[i], 0.0f, 1.0f)
                                    : (app.active ? 1.0f : 0.0f);
            const float line_width = 6.0f + 10.0f * level;
            const float line_alpha = 0.42f + 0.53f * level;
            constexpr float kIndicatorHeight = 2.5f;
            const float line_top = cell.cell.bottom - 5.0f;
            painter.FillRounded({center_x - line_width * 0.5f, line_top,
                                 center_x + line_width * 0.5f, line_top + kIndicatorHeight},
                                kIndicatorHeight * 0.5f,
                                ScaleAlpha(palette_.text_secondary, line_alpha));
        }
    }
}

void DockWindow::DrawAppIcon(Painter& painter,
                             const DockApp& app,
                             const RectF& icon_rect,
                             float opacity) {
    const float radius = std::min(metric::kAppIconRadius, icon_rect.width() * 0.5f);
    if (app.icon) {
        painter.DrawImage(app.icon, icon_rect, opacity, radius);
        return;
    }
    painter.FillRounded(icon_rect, radius, ScaleAlpha(palette_.selected, opacity));
    std::wstring letter = app.name.empty() ? L"?" : app.name.substr(0, 1);
    painter.DrawText(letter, TextStyle::Title2,
                     ScaleAlpha(palette_.text_primary, opacity), icon_rect,
                     DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void DockWindow::DrawDropIndicator(Painter& painter) {
    int insert = -1;
    if (dragging_) {
        insert = drag_insert_;
    } else if (external_drag_ && external_acceptable_) {
        insert = external_insert_;
    }
    if (insert < 0) {
        return;
    }
    const float x = PinnedInsertionX(layout_, insert);
    const float center_y = metric::kWindowPad + metric::kDockHeight * 0.5f;
    const RectF line{x - 1.0f, center_y - 13.0f, x + 1.0f, center_y + 13.0f};
    painter.FillRounded(line, 1.0f, ScaleAlpha(palette_.text_primary, 0.72f));
}

void DockWindow::DrawFloatingIcon(Painter& painter) {
    if (!dragging_) {
        return;
    }
    const DockApp* app = AppAt(drag_model_);
    if (app == nullptr) {
        return;
    }
    // 跟随当前布局的图标基准尺寸：极多固定项时浮动图标同样等比缩小
    float base = metric::kAppIcon;
    for (const auto& cell : layout_.cells) {
        if (cell.model_index == drag_model_) {
            base = std::max(1.0f, cell.icon.height());
            break;
        }
    }
    const float scale = 1.07f;
    const float size = base * scale;
    const float center_y = metric::kWindowPad + metric::kDockHeight * 0.5f;
    const float bottom = center_y + base * 0.5f - 6.0f;
    const RectF icon_rect{drag_x_ - size * 0.5f, bottom - size, drag_x_ + size * 0.5f, bottom};
    DrawAppIcon(painter, *app, icon_rect, 0.97f);
}

}  // namespace gw
