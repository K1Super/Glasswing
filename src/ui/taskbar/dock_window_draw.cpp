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

// 图标入场微上浮量：只做 3 DIP 级位移，错峰观感来自透明度而不是大幅运动
constexpr float kDockEnterItemRiseDip = 3.0f;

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
    const EntrancePhases entrance = entrance_.Sample(AnimationClockSeconds());
    DrawGlass(painter, width_dip, height_dip);
    DrawBrand(painter, entrance);
    DrawEmptyHint(painter, entrance);
    DrawCells(painter, entrance);
    DrawDropIndicator(painter);
    DrawFloatingIcon(painter);
}

void DockWindow::DrawGlass(Painter& painter, float width_dip, float height_dip) {
    const RectF content{metric::kWindowPad, metric::kWindowPad,
                        std::max(metric::kWindowPad, width_dip - metric::kWindowPad),
                        std::max(metric::kWindowPad, height_dip - metric::kWindowPad)};
    // 与任务栏、灵动岛共用的透明玻璃：不铺底色，只保留发丝边，
    // 桌面内容直接透出，整个任务栏不携带任何颜色或灰纱。
    // 浮影主题的玻璃与边框均为全透明，这里只跳过绘制，不引入任何替代底色。
    if (palette_.glass.a > 0.001f) {
        painter.FillRounded(content, metric::kDockRadius, palette_.glass);
    }
    if (palette_.grain_alpha > 0.0f) {
        painter.FillGrain(content, metric::kDockRadius, palette_.grain_color,
                          palette_.grain_alpha);
    }
    const bool drop_highlight = external_drag_ && external_acceptable_;
    if (drop_highlight) {
        painter.DrawRoundedHairline(content, metric::kDockRadius,
                                    ScaleAlpha(palette_.text_primary, 0.34f));
    } else if (palette_.glass_border.a > 0.001f) {
        painter.DrawRoundedHairline(content, metric::kDockRadius, palette_.glass_border);
    }
    if (palette_.inner_shade.a > 0.0f) {
        painter.DrawLine(content.left + metric::kDockRadius, content.bottom - 0.5f,
                         content.right - metric::kDockRadius, content.bottom - 0.5f,
                         palette_.inner_shade, 1.0f);
    }
}

void DockWindow::DrawBrand(Painter& painter, const EntrancePhases& entrance) {
    // 品牌区只展示徽记，不绘制悬停/选中底色；交互反馈全部由振翅动效承担。
    // 内容已完全隐去时跳过矢量徽记绘制：退场滑动的后半段不再有可见内容
    if (entrance.content <= 0.004f) {
        return;
    }
    painter.DrawLogo(layout_.brand.left + 8.0f, layout_.brand.top + 8.0f, 24.0f,
                     entrance.content, logo_motion_.energy());
}

void DockWindow::DrawEmptyHint(Painter& painter, const EntrancePhases& entrance) {
    if (!model_.empty() || entrance.content <= 0.004f) {
        return;
    }
    const RectF hint = layout_.hint;
    RectF first{hint.left, hint.top, hint.right, hint.top + 20.0f};
    RectF second{hint.left, hint.top + 22.0f, hint.right, hint.bottom};
    painter.DrawText(L"将应用拖到这里固定", TextStyle::BodyStrong,
                     ScaleAlpha(palette_.text_secondary, entrance.content), first,
                     DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_FAR);
    painter.DrawText(L"拖动图标或快捷方式即可添加", TextStyle::Micro,
                     ScaleAlpha(palette_.text_tertiary, entrance.content), second,
                     DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
}

void DockWindow::DrawCells(Painter& painter, const EntrancePhases& entrance) {
    // 溢出滚动：图标列裁剪到视口内，滚动时不会盖到品牌徽记或壳体外
    const bool clipped =
        layout_.viewport.width() > 0.0f && painter.PushRoundedClip(layout_.viewport, 8.0f);
    for (size_t i = 0; i < layout_.cells.size() && i < model_.apps.size(); ++i) {
        const DockCell& cell = layout_.cells[i];
        const DockApp& app = model_.apps[i];
        const float shift = i < shifts_.size() ? shifts_[i] : 0.0f;
        if (dragging_ && static_cast<int>(i) == drag_model_) {
            continue;
        }
        // 入场错峰：每格按稳定序号延迟出现，退场时随内容一起衰减
        const float item_alpha = entrance_.ItemProgress(static_cast<int>(i), entrance);
        if (item_alpha <= 0.004f) {
            continue;
        }
        const float center_x = (cell.cell.left + cell.cell.right) * 0.5f + shift;
        // 无背景选中：悬浮反馈完全由图标本体的弹簧放大与上浮承担，
        // 倍率来自整排距离衰减，图标之间像水面一样连续传递。
        const float scale = i < magnify_.size() ? magnify_[i] : 1.0f;
        const float base_icon = std::max(1.0f, cell.icon.height());
        const float icon_size = base_icon * scale;
        float icon_bottom = cell.icon.bottom - (scale - 1.0f) * base_icon * 0.38f;
        // 入场期间图标从略低处落位：位移随透明度收敛，不单独先动
        icon_bottom += (1.0f - item_alpha) * kDockEnterItemRiseDip;
        if (launch_animating_ && launch_model_ == static_cast<int>(i)) {
            const float progress = std::clamp(
                static_cast<float>((AnimationClockSeconds() - launch_started_) / 0.45), 0.0f,
                1.0f);
            icon_bottom -= std::sin(progress * 3.14159265f) * 5.0f;
        }
        RectF icon_rect{center_x - icon_size * 0.5f, icon_bottom - icon_size,
                        center_x + icon_size * 0.5f, icon_bottom};
        // 图标不铺任何衬底：黑色或白色底片都会形成可见方块，破坏图标的纯净边界。
        // 浮影主题在图标下方绘制低透明度镜像：三段重叠的轴对齐裁切形成自上而下
        // 渐隐的倒影，只使用图标自身颜色，不加底色、不加发光、不做逐帧模糊。
        if (app.icon && palette_.reflection_alpha > 0.001f &&
            palette_.reflection_height > 0.001f && item_alpha > 0.004f) {
            const float visible_height = icon_size * palette_.reflection_height;
            // 倒影按原始尺寸镜像，只露出靠近图标的下半段；上亮下暗的裁切层叠出渐隐，
            // 不做纵向压缩，避免出现“缩小的第二枚图标”。
            const RectF mirror{icon_rect.left, icon_rect.bottom + 1.0f, icon_rect.right,
                               icon_rect.bottom + 1.0f + icon_size};
            const float peak = palette_.reflection_alpha * item_alpha;
            constexpr float kBandScale[3] = {1.0f, 0.68f, 0.36f};
            constexpr float kBandWeight[3] = {0.50f, 0.32f, 0.18f};
            for (int band = 0; band < 3; ++band) {
                const RectF clip{mirror.left, mirror.top, mirror.right,
                                 mirror.top + visible_height * kBandScale[band]};
                if (painter.PushAxisClip(clip)) {
                    painter.DrawImageMirrored(app.icon, mirror,
                                              peak * kBandWeight[band]);
                    painter.PopAxisClip();
                }
            }
        }
        DrawAppIcon(painter, app, icon_rect, item_alpha);

        // 原生式运行指示：运行中为 6×2.5 短胶囊，前台激活或悬停时平滑生长到
        // 16×2.5 并提亮；两端取半高圆角，任何宽度下都是圆头，不出现直角端。
        // 出现与消失由存在度连续缩放与淡入淡出，应用启动、关闭不会瞬间跳变。
        const DockIndicator::Level indicator = indicators_.At(i);
        if (indicator.presence > 0.001f) {
            const float presence = std::clamp(indicator.presence, 0.0f, 1.0f);
            const float level = std::clamp(indicator.level, 0.0f, 1.0f);
            const float line_width = (6.0f + 10.0f * level) * presence;
            // 新主题把运行指示提升为主墨，并给出更高的最低存在度，浅底上不会消失。
            const float line_alpha =
                (palette_.indicator_min_alpha +
                 (1.0f - palette_.indicator_min_alpha) * level) *
                presence * item_alpha;
            constexpr float kIndicatorHeight = 2.5f;
            const float line_top = cell.cell.bottom - 5.0f;
            painter.FillRounded({center_x - line_width * 0.5f, line_top,
                                 center_x + line_width * 0.5f, line_top + kIndicatorHeight},
                                kIndicatorHeight * 0.5f,
                                ScaleAlpha(palette_.indicator, line_alpha));
        }
    }
    if (clipped) {
        painter.PopRoundedClip();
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
    float x = PinnedInsertionX(layout_, insert);
    if (layout_.viewport.width() > 0.0f) {
        // 插入位置可能落在滚动列的不可见段：指示线仍在视口内贴边显示
        x = std::clamp(x, layout_.viewport.left + 1.0f, layout_.viewport.right - 1.0f);
    }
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
