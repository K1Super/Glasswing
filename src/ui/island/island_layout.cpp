#include "ui/island/island_layout.h"

#include <algorithm>
#include <cmath>
#include <ctime>

namespace gw {
namespace {

constexpr float kContentPad = 14.0f;
constexpr float kArtworkSize = 108.0f;
constexpr float kClipboardRow = 56.0f;
constexpr float kFilesRow = 52.0f;
constexpr float kScreenshotRow = 60.0f;
constexpr float kRowGap = 4.0f;

// G1 展开态导航：四枚 40×32 图标页签水平居中。
constexpr float kTabW = 40.0f;
constexpr float kTabGap = 12.0f;
constexpr float kTabH = 32.0f;
constexpr float kTabTop = 16.0f;
constexpr float kContentTop = 58.0f;
constexpr float kHitSlop = 4.0f;

float SafeWidth(float width) {
    return std::max(0.0f, width);
}

float SmoothStep(float edge0, float edge1, float value) {
    if (!(edge1 > edge0)) {
        return value >= edge1 ? 1.0f : 0.0f;
    }
    const float unit = std::clamp((value - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return unit * unit * (3.0f - 2.0f * unit);
}

bool Contains(const RectF& rect, float x, float y, float slop = 0.0f) {
    return x >= rect.left - slop && x <= rect.right + slop && y >= rect.top - slop &&
           y <= rect.bottom + slop;
}

IslandHit MakeHit(IslandHit::Kind kind, int index = -1, bool enabled = true) {
    IslandHit hit;
    hit.kind = kind;
    hit.index = index;
    hit.enabled = enabled;
    return hit;
}

// 行命中只落在行本体上，行间 4dip 间隙归属列表空白。
int RowIndexAt(const IslandLayout& layout, float y, float scroll_offset, int count) {
    if (layout.row_height <= 0.0f || count <= 0) {
        return -1;
    }
    const float local = y - layout.list.top + scroll_offset;
    if (local < 0.0f) {
        return -1;
    }
    const float step = layout.row_height + kRowGap;
    const int index = static_cast<int>(local / step);
    if (index < 0 || index >= count) {
        return -1;
    }
    const RectF row = ListRowRect(layout, index, scroll_offset);
    return y >= row.top && y <= row.bottom ? index : -1;
}

}  // namespace

IslandMetrics MetricsFor(IslandState state) {
    IslandMetrics metrics;
    switch (state) {
        case IslandState::Compact:
            metrics.width = metric::kIslandCompactW;
            metrics.height = metric::kIslandCompactH;
            metrics.radius = metric::kIslandCompactRadius;
            break;
        case IslandState::Peek:
            metrics.width = metric::kIslandPeekW;
            metrics.height = metric::kIslandPeekH;
            metrics.radius = metric::kIslandPeekRadius;
            break;
        case IslandState::Expanded:
            metrics.width = metric::kIslandExpandedW;
            metrics.height = metric::kIslandExpandedH;
            metrics.radius = metric::kIslandExpandedRadius;
            break;
    }
    return metrics;
}

IslandMetrics InterpolateMetrics(const IslandMetrics& from, const IslandMetrics& to, float t) {
    const float unit = std::clamp(t, 0.0f, 1.0f);
    IslandMetrics metrics;
    metrics.width = from.width + (to.width - from.width) * unit;
    metrics.height = from.height + (to.height - from.height) * unit;
    metrics.radius = from.radius + (to.radius - from.radius) * unit;
    return metrics;
}

IslandLayout ComputeLayout(IslandState state,
                           IslandTab tab,
                           float content_width,
                           float content_height,
                           int clipboard_count,
                           int file_count,
                           int screenshot_count) {
    IslandLayout layout;
    layout.content = {metric::kWindowPad, metric::kWindowPad,
                      metric::kWindowPad + SafeWidth(content_width),
                      metric::kWindowPad + std::max(0.0f, content_height)};
    if (state != IslandState::Expanded) {
        return layout;
    }
    const RectF& content = layout.content;
    const float tab_row_w = kTabW * static_cast<float>(kIslandTabCount) +
                            kTabGap * static_cast<float>(kIslandTabCount - 1);
    const float tab_left = content.left + (content.width() - tab_row_w) * 0.5f;
    layout.header = {content.left + kContentPad, content.top + kTabTop,
                     content.right - kContentPad, content.top + kTabTop + kTabH};
    layout.segmented = {tab_left, content.top + kTabTop, tab_left + tab_row_w,
                        content.top + kTabTop + kTabH};
    for (int i = 0; i < kIslandTabCount; ++i) {
        const float left = tab_left + static_cast<float>(i) * (kTabW + kTabGap);
        layout.tab[i] = {left, content.top + kTabTop, left + kTabW,
                         content.top + kTabTop + kTabH};
    }

    const float list_top = content.top + kContentTop;
    layout.list = {content.left + kContentPad, list_top, content.right - kContentPad,
                   content.bottom - kContentPad};

    if (tab == IslandTab::Media) {
        const float art_top = layout.list.top + 2.0f;
        layout.art = {layout.list.left, art_top, layout.list.left + kArtworkSize,
                      art_top + kArtworkSize};
        const float text_left = layout.art.right + 18.0f;
        const float text_width = std::max(0.0f, layout.list.right - text_left);
        layout.title = {text_left, art_top + 2.0f, text_left + text_width, art_top + 28.0f};
        layout.artist = {text_left, art_top + 30.0f, text_left + text_width, art_top + 48.0f};
        layout.meta = {text_left, art_top + 50.0f, text_left + text_width, art_top + 66.0f};
        const float progress_y = layout.list.top + 126.0f;
        layout.progress_track = {layout.list.left, progress_y, layout.list.right,
                                 progress_y + 2.0f};
        layout.progress_hit = {layout.list.left, progress_y - 8.0f, layout.list.right,
                               progress_y + 22.0f};
        const float controls_top = layout.list.top + 158.0f;
        layout.play = {content.left + (content.width() - 42.0f) * 0.5f, controls_top,
                       content.left + (content.width() + 42.0f) * 0.5f, controls_top + 42.0f};
        layout.previous = {layout.play.left - 52.0f, controls_top + 3.0f,
                           layout.play.left - 12.0f, controls_top + 39.0f};
        layout.next = {layout.play.right + 12.0f, controls_top + 3.0f,
                       layout.play.right + 52.0f, controls_top + 39.0f};
        layout.row_height = 0.0f;
        layout.visible_rows = 0;
        layout.clear_button = {};
        layout.drop_zone = {};
    } else if (tab == IslandTab::Clipboard) {
        layout.row_height = kClipboardRow;
        layout.list.top += 30.0f;
        layout.visible_rows = std::max(
            0, static_cast<int>((layout.list.height() + kRowGap) / (kClipboardRow + kRowGap)));
        layout.clear_button = {layout.list.right - 52.0f,
                               content.top + kContentTop + 4.0f, layout.list.right,
                               content.top + kContentTop + 26.0f};
        if (clipboard_count <= 0) {
            layout.clear_button = {};
        }
        layout.drop_zone = {};
    } else if (tab == IslandTab::Screenshots) {
        layout.row_height = kScreenshotRow;
        layout.list.top += 30.0f;
        layout.visible_rows = std::max(
            0, static_cast<int>((layout.list.height() + kRowGap) / (kScreenshotRow + kRowGap)));
        layout.clear_button = {layout.list.right - 52.0f,
                               content.top + kContentTop + 4.0f, layout.list.right,
                               content.top + kContentTop + 26.0f};
        if (screenshot_count <= 0) {
            layout.clear_button = {};
        }
        layout.drop_zone = {};
    } else {
        layout.row_height = kFilesRow;
        layout.list.top += 30.0f;
        layout.visible_rows = std::max(
            0, static_cast<int>((layout.list.height() + kRowGap) / (kFilesRow + kRowGap)));
        layout.clear_button = {layout.list.right - 52.0f,
                               content.top + kContentTop + 4.0f, layout.list.right,
                               content.top + kContentTop + 26.0f};
        if (file_count <= 0) {
            layout.clear_button = {};
        }
        layout.drop_zone = {layout.list.left, layout.list.top, layout.list.right,
                            layout.list.bottom};
        if (file_count > 0) {
            layout.drop_zone = {};
        }
    }
    return layout;
}

RectF ListRowRect(const IslandLayout& layout, int index, float scroll_offset) {
    const float top = layout.list.top + static_cast<float>(index) * (layout.row_height + kRowGap) -
                      scroll_offset;
    return {layout.list.left, top, layout.list.right, top + layout.row_height};
}

RectF HoverPlayButton(const IslandMetrics& metrics) {
    const float size = 32.0f;
    const float right = metric::kWindowPad + metrics.width - 13.0f;
    const float top = metric::kWindowPad + (metrics.height - size) * 0.5f;
    return {right - size, top, right, top + size};
}

RectF FileShowRect(const RectF& row) {
    return {row.right - 96.0f, row.top + 14.0f, row.right - 52.0f, row.top + 38.0f};
}

RectF FileRemoveRect(const RectF& row) {
    return {row.right - 48.0f, row.top + 14.0f, row.right - 4.0f, row.top + 38.0f};
}

RectF ClipboardCopyRect(const RectF& row) {
    return FileShowRect(row);
}

RectF ClipboardRemoveRect(const RectF& row) {
    return FileRemoveRect(row);
}

RectF ScreenshotPreviewImageRect(const IslandLayout& layout) {
    return {layout.list.left, layout.list.top, layout.list.right, layout.list.bottom - 46.0f};
}

RectF ScreenshotPreviewMetaRect(const IslandLayout& layout) {
    return {layout.list.left, layout.list.bottom - 46.0f, layout.list.right,
            layout.list.bottom - 28.0f};
}

RectF ScreenshotPreviewActionRect(const IslandLayout& layout, int index) {
    constexpr float kActionW = 48.0f;
    constexpr float kActionH = 24.0f;
    constexpr float kActionGap = 8.0f;
    constexpr int kActionCount = 4;
    const int clamped = std::clamp(index, 0, kActionCount - 1);
    const float row_left =
        layout.list.right -
        (kActionW * static_cast<float>(kActionCount) +
         kActionGap * static_cast<float>(kActionCount - 1)) +
        static_cast<float>(clamped) * (kActionW + kActionGap);
    const float top = layout.list.bottom - kActionH;
    return {row_left, top, row_left + kActionW, layout.list.bottom};
}

bool IslandHit::actionable() const {
    if (!enabled) {
        return false;
    }
    switch (kind) {
        case Kind::Expand:
        case Kind::PeekPlay:
        case Kind::Tab:
        case Kind::Play:
        case Kind::Previous:
        case Kind::Next:
        case Kind::Progress:
        case Kind::Clear:
        case Kind::ClipboardRow:
        case Kind::ClipboardRemove:
        case Kind::ScreenshotRow:
        case Kind::ScreenshotCopy:
        case Kind::ScreenshotRemove:
        case Kind::ScreenshotPreview:
        case Kind::ScreenshotPreviewCopy:
        case Kind::ScreenshotPreviewOpen:
        case Kind::ScreenshotPreviewReveal:
        case Kind::ScreenshotPreviewRemove:
        case Kind::FileRow:
        case Kind::FileShow:
        case Kind::FileRemove:
            return true;
        default:
            return false;
    }
}

bool IslandHit::scrollable() const {
    return kind == Kind::ClipboardRow || kind == Kind::ScreenshotRow ||
           kind == Kind::FileRow || kind == Kind::ListSurface;
}

IslandHit::Kind ScreenshotPreviewActionKind(int index) {
    switch (index) {
        case 0:
            return IslandHit::Kind::ScreenshotPreviewCopy;
        case 1:
            return IslandHit::Kind::ScreenshotPreviewOpen;
        case 2:
            return IslandHit::Kind::ScreenshotPreviewReveal;
        default:
            return IslandHit::Kind::ScreenshotPreviewRemove;
    }
}

IslandHit HitTestIsland(const IslandHitInput& input) {
    const IslandMetrics metrics = MetricsFor(input.state);
    const IslandLayout layout = ComputeLayout(input.state, input.tab, metrics.width,
                                              metrics.height, input.clipboard_count,
                                              input.file_count, input.screenshot_count);
    if (!RoundedRectContains(layout.content, metrics.radius, input.x, input.y)) {
        return MakeHit(IslandHit::Kind::None, -1, false);
    }

    if (input.state == IslandState::Compact) {
        return MakeHit(IslandHit::Kind::Expand);
    }
    if (input.state == IslandState::Peek) {
        if (input.media_available && input.media_can_toggle &&
            Contains(HoverPlayButton(metrics), input.x, input.y, kHitSlop)) {
            return MakeHit(IslandHit::Kind::PeekPlay);
        }
        return MakeHit(IslandHit::Kind::Expand);
    }

    for (int i = 0; i < kIslandTabCount; ++i) {
        if (Contains(layout.tab[i], input.x, input.y)) {
            return MakeHit(IslandHit::Kind::Tab, i);
        }
    }

    if (input.tab == IslandTab::Media) {
        if (!input.media_available) {
            return MakeHit(IslandHit::Kind::Blank, -1, false);
        }
        if (Contains(layout.play, input.x, input.y, kHitSlop)) {
            return MakeHit(IslandHit::Kind::Play, -1, input.media_can_toggle);
        }
        if (Contains(layout.previous, input.x, input.y, kHitSlop)) {
            return MakeHit(IslandHit::Kind::Previous, -1, input.media_can_previous);
        }
        if (Contains(layout.next, input.x, input.y, kHitSlop)) {
            return MakeHit(IslandHit::Kind::Next, -1, input.media_can_next);
        }
        if (Contains(layout.progress_hit, input.x, input.y)) {
            return MakeHit(IslandHit::Kind::Progress, -1, input.media_can_seek);
        }
        return MakeHit(IslandHit::Kind::Blank, -1, false);
    }

    if (!(input.tab == IslandTab::Screenshots && input.screenshot_open) &&
        layout.clear_button.width() > 0.0f &&
        Contains(layout.clear_button, input.x, input.y, kHitSlop)) {
        return MakeHit(IslandHit::Kind::Clear);
    }

    if (!Contains(layout.list, input.x, input.y)) {
        return MakeHit(IslandHit::Kind::Blank, -1, false);
    }

    if (input.tab == IslandTab::Files && input.file_count <= 0 &&
        layout.drop_zone.width() > 0.0f &&
        Contains(layout.drop_zone, input.x, input.y)) {
        // 空暂存区是可投放表面而不是空白：点击不应关闭面板
        return MakeHit(IslandHit::Kind::DropZone, -1, false);
    }

    if (input.tab == IslandTab::Clipboard) {
        const int row = RowIndexAt(layout, input.y, input.scroll, input.clipboard_count);
        if (row >= 0) {
            const RectF row_rect = ListRowRect(layout, row, input.scroll);
            // 行内移除与文件行同规则：只在悬停行上可见，可见时才是可命中控件
            if (input.hover_row == row &&
                Contains(ClipboardRemoveRect(row_rect), input.x, input.y)) {
                return MakeHit(IslandHit::Kind::ClipboardRemove, row);
            }
            return MakeHit(IslandHit::Kind::ClipboardRow, row);
        }
        return MakeHit(IslandHit::Kind::ListSurface, -1, false);
    }

    if (input.tab == IslandTab::Screenshots) {
        if (input.screenshot_open) {
            // 预览态：图像区任意点击返回，四枚动作按钮优先命中
            for (int i = 0; i < 4; ++i) {
                if (Contains(ScreenshotPreviewActionRect(layout, i), input.x, input.y)) {
                    return MakeHit(ScreenshotPreviewActionKind(i), i);
                }
            }
            return MakeHit(IslandHit::Kind::ScreenshotPreview);
        }
        const int row = RowIndexAt(layout, input.y, input.scroll, input.screenshot_count);
        if (row >= 0) {
            const RectF row_rect = ListRowRect(layout, row, input.scroll);
            if (input.hover_row == row) {
                if (Contains(ClipboardCopyRect(row_rect), input.x, input.y)) {
                    return MakeHit(IslandHit::Kind::ScreenshotCopy, row);
                }
                if (Contains(ClipboardRemoveRect(row_rect), input.x, input.y)) {
                    return MakeHit(IslandHit::Kind::ScreenshotRemove, row);
                }
            }
            return MakeHit(IslandHit::Kind::ScreenshotRow, row);
        }
        return MakeHit(IslandHit::Kind::ListSurface, -1, false);
    }

    const int row = RowIndexAt(layout, input.y, input.scroll, input.file_count);
    if (row >= 0) {
        const RectF row_rect = ListRowRect(layout, row, input.scroll);
        if (input.hover_row == row) {
            // 行操作只在悬停行上可见；可见时才是可命中控件。
            // 两个按钮之间只留 4dip，命中不外扩，避免“显示/移除”互相抢占。
            if (Contains(FileShowRect(row_rect), input.x, input.y)) {
                return MakeHit(IslandHit::Kind::FileShow, row);
            }
            if (Contains(FileRemoveRect(row_rect), input.x, input.y)) {
                return MakeHit(IslandHit::Kind::FileRemove, row);
            }
        }
        return MakeHit(IslandHit::Kind::FileRow, row);
    }
    return MakeHit(IslandHit::Kind::ListSurface, -1, false);
}

float ContentOutAlpha(float morph_unit) {
    const float unit = std::clamp(morph_unit, 0.0f, 1.0f);
    return 1.0f - SmoothStep(0.0f, 0.34f, unit);
}

float ContentInAlpha(float morph_unit) {
    const float unit = std::clamp(morph_unit, 0.0f, 1.0f);
    return SmoothStep(0.40f, 0.96f, unit);
}

float ListContentHeight(int count, float row_height, float gap) {
    if (count <= 0 || row_height <= 0.0f) {
        return 0.0f;
    }
    const float rows = static_cast<float>(count);
    return rows * row_height + (rows - 1.0f) * gap;
}

float MaxScrollOffset(int count, float row_height, float gap, float view_height) {
    return std::max(0.0f, ListContentHeight(count, row_height, gap) - view_height);
}

std::wstring FormatDuration(double seconds) {
    if (seconds <= 0.0 || !std::isfinite(seconds)) {
        return L"0:00";
    }
    const int total = static_cast<int>(std::lround(seconds));
    const int minutes = total / 60;
    const int remainder = total % 60;
    wchar_t buffer[32]{};
    swprintf_s(buffer, L"%d:%02d", minutes, remainder);
    return buffer;
}

std::wstring FormatClock(std::uint64_t unix_ms) {
    const std::time_t time = static_cast<std::time_t>(unix_ms / 1000ull);
    std::tm local{};
    localtime_s(&local, &time);
    wchar_t buffer[16]{};
    swprintf_s(buffer, L"%02d:%02d", local.tm_hour, local.tm_min);
    return buffer;
}

}  // namespace gw
