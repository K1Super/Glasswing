#include "ui/taskbar/preview/preview_layout.h"

#include "ui/core/theme/theme.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace gw {
namespace {

// 卡片宽度下限：保证标题行图标、标题与右上角关闭按钮始终可读
constexpr float kMinCardWidth = 120.0f;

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

SIZE PreviewThumbSize(const SIZE& source) {
    const int max_width = static_cast<int>(metric::kPreviewCardWidth);
    const int max_height = static_cast<int>(metric::kPreviewWellHeight);
    if (source.cx <= 0 || source.cy <= 0) {
        return SIZE{max_width,
                    static_cast<LONG>(std::lround(max_width * 9.0 / 16.0))};
    }
    const double aspect = static_cast<double>(source.cx) / static_cast<double>(source.cy);
    int width = max_width;
    int height = static_cast<int>(std::lround(static_cast<double>(max_width) / aspect));
    if (height > max_height) {
        height = max_height;
        width = static_cast<int>(std::lround(static_cast<double>(max_height) * aspect));
    }
    return SIZE{std::max(1, width), std::max(1, height)};
}

bool IsIconicPlaceholderSize(const SIZE& size) {
    // 最小化窗口的 GetWindowRect 是任务栏图标占位矩形（约 160×28），
    // 宽而极扁；DWM 对缺少缓存帧的最小化窗口也可能返回同样形态的尺寸。
    return size.cx > 0 && size.cy > 0 && size.cx <= 200 && size.cy <= 60;
}

PreviewLayout ComputePreviewLayout(const std::vector<SIZE>& sources, int scroll_offset,
                                   float work_width_dip) {
    PreviewLayout layout;
    const int total = static_cast<int>(sources.size());
    const int per_view = PreviewVisibleCards(work_width_dip);
    const int visible = std::min(total, per_view);
    layout.visible_count = visible;
    layout.scroll_max = std::max(0, total - visible);
    layout.scroll_offset = std::clamp(scroll_offset, 0, layout.scroll_max);
    layout.scrollable = layout.scroll_max > 0;

    // 逐窗口求自适应画面尺寸与卡片宽度，先得到面板总宽与最高的卡片。
    struct Draft {
        SIZE thumb{};
        float card_width{0.0f};
        float card_height{0.0f};
    };
    std::vector<Draft> drafts;
    drafts.reserve(static_cast<size_t>(visible));
    float inner_width = 0.0f;
    float max_card_height = 0.0f;
    for (int slot = 0; slot < visible; ++slot) {
        const SIZE thumb =
            PreviewThumbSize(sources[static_cast<size_t>(layout.scroll_offset + slot)]);
        Draft draft;
        draft.thumb = thumb;
        draft.card_width = std::max(static_cast<float>(thumb.cx), kMinCardWidth);
        draft.card_height = metric::kPreviewTitleHeight + metric::kPreviewTitleGap +
                            static_cast<float>(thumb.cy);
        inner_width += draft.card_width;
        if (slot + 1 < visible) {
            inner_width += metric::kPreviewCardGap;
        }
        max_card_height = std::max(max_card_height, draft.card_height);
        drafts.push_back(draft);
    }

    // 坐标系与任务栏一致：原点为窗口客户区，玻璃四周的抗锯齿边计入布局宽度。
    const float base = metric::kWindowPad + metric::kPreviewPad;
    layout.width_dip = metric::kWindowPad * 2.0f + metric::kPreviewPad * 2.0f + inner_width;
    layout.height_dip =
        metric::kWindowPad * 2.0f + metric::kPreviewPad * 2.0f + max_card_height;

    // 面板右上角统一关闭按钮：与标题行同高，末张卡片标题为其预留空间
    layout.close.right = layout.width_dip - metric::kWindowPad - metric::kPreviewPad;
    layout.close.left = layout.close.right - metric::kPreviewCloseHit;
    const float close_top =
        base + (metric::kPreviewTitleHeight - metric::kPreviewCloseHit) * 0.5f;
    layout.close.top = close_top;
    layout.close.bottom = close_top + metric::kPreviewCloseHit;

    float left = base;
    for (int slot = 0; slot < visible; ++slot) {
        const Draft& draft = drafts[static_cast<size_t>(slot)];
        PreviewCardLayout card;
        card.card = {left, base, left + draft.card_width, base + draft.card_height};
        const float icon_top =
            base + (metric::kPreviewTitleHeight - metric::kPreviewTitleIcon) * 0.5f;
        card.icon = {left + metric::kPreviewTitleIconInset, icon_top,
                     left + metric::kPreviewTitleIconInset + metric::kPreviewTitleIcon,
                     icon_top + metric::kPreviewTitleIcon};
        const float title_left = card.icon.right + metric::kPreviewTitleIconGap;
        float title_right = card.card.right - metric::kPreviewTitleIconInset;
        if (slot == visible - 1) {
            // 右上角关闭按钮压在末张卡片标题行上，标题提前收口避免被遮挡
            title_right = std::min(title_right, layout.close.left - 8.0f);
        }
        card.title = {title_left, base, std::max(title_left, title_right),
                      base + metric::kPreviewTitleHeight};
        const float well_left =
            left + (draft.card_width - static_cast<float>(draft.thumb.cx)) * 0.5f;
        const float well_top = base + metric::kPreviewTitleHeight + metric::kPreviewTitleGap;
        card.well = {well_left, well_top,
                     well_left + static_cast<float>(draft.thumb.cx),
                     well_top + static_cast<float>(draft.thumb.cy)};
        card.window_index = layout.scroll_offset + slot;
        layout.cards.push_back(card);
        left += draft.card_width + metric::kPreviewCardGap;
    }
    return layout;
}

PreviewLayout ComputePreviewLayout(int window_count, int scroll_offset, float work_width_dip) {
    std::vector<SIZE> sources;
    const int total = std::max(0, window_count);
    sources.reserve(static_cast<size_t>(total));
    for (int i = 0; i < total; ++i) {
        sources.push_back(SIZE{1920, 1080});
    }
    return ComputePreviewLayout(sources, scroll_offset, work_width_dip);
}

int HitPreviewCard(const PreviewLayout& layout, float x, float y) {
    // 面板右上角关闭按钮不属于任何卡片
    if (x >= layout.close.left && x <= layout.close.right && y >= layout.close.top &&
        y <= layout.close.bottom) {
        return -1;
    }
    for (const auto& card : layout.cards) {
        if (x < card.card.left || x > card.card.right || y < card.card.top ||
            y > card.card.bottom) {
            continue;
        }
        return card.window_index;
    }
    return -1;
}

bool HitPreviewClose(const PreviewLayout& layout, float x, float y) {
    return x >= layout.close.left && x <= layout.close.right && y >= layout.close.top &&
           y <= layout.close.bottom;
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

bool PreviewWindowSetEquals(const std::vector<PreviewWindowEntry>& left,
                            const std::vector<PreviewWindowEntry>& right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (const auto& entry : left) {
        if (entry.hwnd == nullptr) {
            return false;
        }
        const bool found =
            std::any_of(right.begin(), right.end(), [&](const PreviewWindowEntry& other) {
                return other.hwnd == entry.hwnd;
            });
        if (!found) {
            return false;
        }
    }
    return true;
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

bool PreviewMarqueeNeedsMeasure(int cached_window,
                                const std::wstring& cached_title,
                                unsigned cached_dpi,
                                int window_index,
                                const std::wstring& title,
                                unsigned dpi) {
    // 窗口切换、标题变化或测量 DPI 变化都必须重测宽度并从起点重新计时；
    // 缓存窗口为 -1 表示尚未测量，绝不能沿用上一次的宽度与起点
    if (cached_window < 0 || cached_window != window_index) {
        return true;
    }
    if (cached_title != title) {
        return true;
    }
    return cached_dpi != (dpi > 0 ? dpi : 96);
}

}  // namespace gw
