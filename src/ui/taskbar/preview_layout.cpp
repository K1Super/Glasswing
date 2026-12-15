#include "ui/taskbar/preview_layout.h"

#include "ui/core/theme.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace gw {
namespace {

float InnerWidth(int visible) {
    if (visible <= 0) {
        return 0.0f;
    }
    return static_cast<float>(visible) * metric::kPreviewCardWidth +
           static_cast<float>(visible - 1) * metric::kPreviewCardGap;
}

float CardHeight() {
    return metric::kPreviewTitleHeight + metric::kPreviewTitleGap +
           metric::kPreviewWellHeight;
}

}  // namespace

int PreviewVisibleCards(float work_width_dip) {
    // 面板左右各留固定屏幕边距与玻璃内边距；把最后一段卡片间距补回来再折算数量。
    const float usable = work_width_dip - metric::kPreviewScreenMargin * 2.0f -
                         metric::kPreviewPad * 2.0f + metric::kPreviewCardGap;
    const float step = metric::kPreviewCardWidth + metric::kPreviewCardGap;
    if (usable <= 0.0f || step <= 0.0f) {
        return 1;
    }
    const int count = static_cast<int>(std::floor(usable / step));
    return std::clamp(count, 1, metric::kPreviewMaxVisible);
}

PreviewLayout ComputePreviewLayout(int window_count, int scroll_offset, float work_width_dip) {
    PreviewLayout layout;
    const int total = std::max(0, window_count);
    const int per_view = PreviewVisibleCards(work_width_dip);
    const int visible = std::min(total, per_view);
    layout.visible_count = visible;
    layout.scroll_max = std::max(0, total - visible);
    layout.scroll_offset = std::clamp(scroll_offset, 0, layout.scroll_max);
    layout.scrollable = layout.scroll_max > 0;

    const float inner = InnerWidth(visible);
    // 坐标系与任务栏一致：原点为窗口客户区，玻璃四周的抗锯齿边计入布局宽度。
    const float base = metric::kWindowPad + metric::kPreviewPad;
    layout.width_dip = metric::kWindowPad * 2.0f + metric::kPreviewPad * 2.0f + inner;
    layout.height_dip = metric::kWindowPad * 2.0f + metric::kPreviewPad * 2.0f + CardHeight();

    const float card_top = base;
    for (int slot = 0; slot < visible; ++slot) {
        const float left = base + static_cast<float>(slot) *
                                      (metric::kPreviewCardWidth + metric::kPreviewCardGap);
        PreviewCardLayout card;
        card.card = {left, card_top, left + metric::kPreviewCardWidth,
                     card_top + CardHeight()};
        const float icon_top =
            card_top + (metric::kPreviewTitleHeight - metric::kPreviewTitleIcon) * 0.5f;
        card.icon = {left + metric::kPreviewTitleIconInset, icon_top,
                     left + metric::kPreviewTitleIconInset + metric::kPreviewTitleIcon,
                     icon_top + metric::kPreviewTitleIcon};
        const float close_right = card.card.right - metric::kPreviewTitleIconInset;
        card.close = {close_right - metric::kPreviewCloseHit,
                      card_top + (metric::kPreviewTitleHeight - metric::kPreviewCloseHit) * 0.5f,
                      close_right,
                      card_top + (metric::kPreviewTitleHeight - metric::kPreviewCloseHit) * 0.5f +
                          metric::kPreviewCloseHit};
        const float title_left = card.icon.right + metric::kPreviewTitleIconGap;
        card.title = {title_left, card_top,
                      std::max(title_left, card.close.left - 6.0f),
                      card_top + metric::kPreviewTitleHeight};
        const float well_top =
            card_top + metric::kPreviewTitleHeight + metric::kPreviewTitleGap;
        card.well = {left, well_top, left + metric::kPreviewCardWidth,
                     well_top + metric::kPreviewWellHeight};
        card.window_index = layout.scroll_offset + slot;
        layout.cards.push_back(card);
    }
    return layout;
}

RectF FitPreviewThumb(const RectF& well, float source_aspect) {
    const RectF inner{well.left + 1.0f, well.top + 1.0f, well.right - 1.0f,
                      well.bottom - 1.0f};
    const float inner_width = inner.width();
    const float inner_height = inner.height();
    if (inner_width <= 0.0f || inner_height <= 0.0f) {
        return inner;
    }
    if (!std::isfinite(source_aspect) || source_aspect <= 0.0f) {
        return inner;
    }
    float width = inner_width;
    float height = width / source_aspect;
    if (height > inner_height) {
        height = inner_height;
        width = height * source_aspect;
    }
    width = std::clamp(width, 1.0f, inner_width);
    height = std::clamp(height, 1.0f, inner_height);
    const float left = inner.left + (inner_width - width) * 0.5f;
    const float top = inner.top + (inner_height - height) * 0.5f;
    return {left, top, left + width, top + height};
}

int HitPreviewCard(const PreviewLayout& layout, float x, float y) {
    for (const auto& card : layout.cards) {
        if (x < card.card.left || x > card.card.right || y < card.card.top ||
            y > card.card.bottom) {
            continue;
        }
        // 关闭区属于独立热区，避免点关闭时同时触发卡片切换
        if (x >= card.close.left && x <= card.close.right && y >= card.close.top &&
            y <= card.close.bottom) {
            return -1;
        }
        return card.window_index;
    }
    return -1;
}

int HitPreviewClose(const PreviewLayout& layout, float x, float y) {
    for (const auto& card : layout.cards) {
        if (x >= card.close.left && x <= card.close.right && y >= card.close.top &&
            y <= card.close.bottom) {
            return card.window_index;
        }
    }
    return -1;
}

void ReconcilePreviewWindows(std::vector<PreviewWindowEntry>& order,
                             const std::vector<PreviewWindowEntry>& incoming) {
    std::map<HWND, const PreviewWindowEntry*> incoming_by_handle;
    for (const auto& entry : incoming) {
        if (entry.hwnd != nullptr) {
            incoming_by_handle[entry.hwnd] = &entry;
        }
    }
    std::vector<PreviewWindowEntry> next;
    next.reserve(order.size() + incoming.size());
    for (auto& entry : order) {
        const auto found = incoming_by_handle.find(entry.hwnd);
        if (found == incoming_by_handle.end()) {
            continue;
        }
        entry.title = found->second->title;
        next.push_back(std::move(entry));
    }
    for (const auto& entry : incoming) {
        if (entry.hwnd == nullptr) {
            continue;
        }
        const bool existing =
            std::any_of(next.begin(), next.end(),
                        [&](const PreviewWindowEntry& kept) { return kept.hwnd == entry.hwnd; });
        if (!existing) {
            next.push_back(entry);
        }
    }
    order = std::move(next);
}

RECT PreviewRectToPixels(const RectF& rect, int origin_x, int origin_y, unsigned dpi) {
    const float scale = dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
    RECT result{};
    result.left = origin_x + static_cast<LONG>(std::lround(rect.left * scale));
    result.top = origin_y + static_cast<LONG>(std::lround(rect.top * scale));
    result.right = origin_x + static_cast<LONG>(std::lround(rect.right * scale));
    result.bottom = origin_y + static_cast<LONG>(std::lround(rect.bottom * scale));
    return result;
}

}  // namespace gw
