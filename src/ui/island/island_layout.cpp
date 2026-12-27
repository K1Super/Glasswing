#include "ui/island/island_layout.h"

#include <algorithm>
#include <cmath>
#include <ctime>

namespace gw {
namespace {

constexpr float kContentPad = 14.0f;
constexpr float kArtworkSize = 108.0f;
constexpr float kClipboardRow = 56.0f;
constexpr float kScreenshotRow = 60.0f;

// 暂存页网格：三列、格子 116×87、间距 8、左右各留 4dip。
// 背景块宽度由格子内边决定，文件名始终单行省略，不会因长名改变块尺寸。
constexpr int kFileGridColumns = 3;
constexpr float kFileCellHeight = 87.0f;
constexpr float kFileCellGap = 8.0f;
constexpr float kFileGridMargin = 4.0f;
constexpr float kFileIconSize = 48.0f;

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

// 行命中只落在行本体上，行间隙归属内容表面。
int RowIndexAt(const IslandLayout& layout, float y, float scroll_offset, int count) {
    if (layout.row_height <= 0.0f || count <= 0) {
        return -1;
    }
    const float local = y - layout.list.top + scroll_offset;
    if (local < 0.0f) {
        return -1;
    }
    const float step = layout.row_height + layout.row_gap;
    const int index = static_cast<int>(local / step);
    if (index < 0 || index >= count) {
        return -1;
    }
    const RectF row = ListRowRect(layout, index, scroll_offset);
    return y >= row.top && y <= row.bottom ? index : -1;
}

// 格子列宽由列表宽度派生，绘制与命中共用同一份结果，避免两处各自推导
struct GridMetrics {
    float cell_width{0.0f};
    float pitch_x{0.0f};
    float pitch_y{0.0f};
};

GridMetrics GridFor(const IslandLayout& layout) {
    GridMetrics metrics;
    if (layout.columns <= 0) {
        return metrics;
    }
    const float usable = layout.list.width() - kFileGridMargin * 2.0f -
                         static_cast<float>(layout.columns - 1) * layout.row_gap;
    metrics.cell_width = std::max(0.0f, usable / static_cast<float>(layout.columns));
    metrics.pitch_x = metrics.cell_width + layout.row_gap;
    metrics.pitch_y = layout.row_height + layout.row_gap;
    return metrics;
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

IslandMetrics IslandSurfaceEnvelope() {
    const IslandMetrics compact = MetricsFor(IslandState::Compact);
    const IslandMetrics peek = MetricsFor(IslandState::Peek);
    const IslandMetrics expanded = MetricsFor(IslandState::Expanded);
    IslandMetrics envelope;
    envelope.width = std::max(compact.width, std::max(peek.width, expanded.width));
    envelope.height = std::max(compact.height, std::max(peek.height, expanded.height));
    envelope.radius = expanded.radius;
    return envelope;
}

IslandMetrics InterpolateMetrics(const IslandMetrics& from, const IslandMetrics& to, float t) {
    const float unit = std::clamp(t, 0.0f, 1.0f);
    IslandMetrics metrics;
    metrics.width = from.width + (to.width - from.width) * unit;
    metrics.height = from.height + (to.height - from.height) * unit;
    metrics.radius = from.radius + (to.radius - from.radius) * unit;
    return metrics;
}

PeekBrandLayout ComputePeekBrandLayout(float t) {
    constexpr float kBrandPadX = 14.0f;
    constexpr float kBrandSizeFrom = 18.0f;
    constexpr float kBrandSizeTo = 20.0f;
    const float unit = std::clamp(t, 0.0f, 1.0f);
    PeekBrandLayout layout;
    // 锚点与媒体在场解耦：两套内容族、提示层与常驻层共用同一条左轴
    layout.x = metric::kWindowPad + kBrandPadX;
    layout.size = kBrandSizeFrom + (kBrandSizeTo - kBrandSizeFrom) * unit;
    return layout;
}

IslandLayout ComputeLayout(IslandState state,
                           IslandTab tab,
                           float content_width,
                           float content_height,
                           int file_count) {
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
        layout.drop_zone = {};
    } else if (tab == IslandTab::Clipboard) {
        layout.row_height = kClipboardRow;
        layout.list.top += 30.0f;
        layout.visible_rows = std::max(
            0, static_cast<int>((layout.list.height() + layout.row_gap) /
                                (layout.row_height + layout.row_gap)));
        // 清空与行操作都收进右键面板，列表头不保留按钮
        layout.drop_zone = {};
    } else if (tab == IslandTab::Screenshots) {
        layout.row_height = kScreenshotRow;
        layout.list.top += 30.0f;
        layout.visible_rows = std::max(
            0, static_cast<int>((layout.list.height() + layout.row_gap) /
                                (layout.row_height + layout.row_gap)));
        // 清空与行操作都收进右键面板，列表头不保留按钮
        layout.drop_zone = {};
    } else {
        // 暂存页：桌面式图标网格，行高即格子高，行间距更大
        layout.row_height = kFileCellHeight;
        layout.row_gap = kFileCellGap;
        layout.columns = kFileGridColumns;
        layout.list.top += 30.0f;
        layout.visible_rows = std::max(
            0, static_cast<int>((layout.list.height() + layout.row_gap) /
                                (layout.row_height + layout.row_gap)));
        layout.drop_zone = {layout.list.left, layout.list.top, layout.list.right,
                            layout.list.bottom};
        if (file_count > 0) {
            layout.drop_zone = {};
        }
    }
    return layout;
}

RectF ListRowRect(const IslandLayout& layout, int index, float scroll_offset) {
    const float top =
        layout.list.top + static_cast<float>(index) * (layout.row_height + layout.row_gap) -
        scroll_offset;
    return {layout.list.left, top, layout.list.right, top + layout.row_height};
}

int GridRowCount(int count, int columns) {
    if (count <= 0 || columns <= 0) {
        return 0;
    }
    return (count + columns - 1) / columns;
}

RectF GridCellRect(const IslandLayout& layout, int index, float scroll_offset) {
    const GridMetrics grid = GridFor(layout);
    if (layout.columns <= 0 || index < 0 || grid.cell_width <= 0.0f) {
        return {};
    }
    const int column = index % layout.columns;
    const int row = index / layout.columns;
    const float left =
        layout.list.left + kFileGridMargin + static_cast<float>(column) * grid.pitch_x;
    const float top = layout.list.top + static_cast<float>(row) * grid.pitch_y - scroll_offset;
    return {left, top, left + grid.cell_width, top + layout.row_height};
}

int GridIndexAt(const IslandLayout& layout, float x, float y, float scroll_offset, int count) {
    const GridMetrics grid = GridFor(layout);
    if (layout.columns <= 0 || count <= 0 || grid.cell_width <= 0.0f) {
        return -1;
    }
    if (!Contains(layout.list, x, y)) {
        return -1;
    }
    const float local_x = x - layout.list.left - kFileGridMargin;
    const float local_y = y - layout.list.top + scroll_offset;
    if (local_x < 0.0f || local_y < 0.0f) {
        return -1;
    }
    // 格子间隙统一归属左格（左上格）：网格起点带 4dip 内边、格距按完整 pitch 推导，
    // 缝隙整段落入前一格；否则每条缝都会变成点击即关闭面板的死区
    int column = static_cast<int>(local_x / grid.pitch_x);
    column = std::clamp(column, 0, layout.columns - 1);
    const int row = static_cast<int>(local_y / grid.pitch_y);
    if (row < 0) {
        return -1;
    }
    const int index = row * layout.columns + column;
    if (index < 0 || index >= count) {
        return -1;
    }
    return index;
}

int ContentRowCount(const IslandLayout& layout, int count) {
    return layout.columns > 0 ? GridRowCount(count, layout.columns) : count;
}

float SnapScrollToRow(float value, float step, float max_scroll) {
    const float limit = std::max(0.0f, max_scroll);
    if (step <= 0.0f) {
        return std::clamp(value, 0.0f, limit);
    }
    return std::clamp(std::round(value / step) * step, 0.0f, limit);
}

float ScrollToRevealRow(int index,
                        int columns,
                        float row_height,
                        float row_gap,
                        float view_height,
                        float current_scroll,
                        float max_scroll) {
    const float limit = std::max(0.0f, max_scroll);
    if (index < 0 || row_height <= 0.0f || view_height <= 0.0f) {
        return std::clamp(current_scroll, 0.0f, limit);
    }
    const int column_count = std::max(1, columns);
    const float row = static_cast<float>(index / column_count);
    const float step = row_height + std::max(0.0f, row_gap);
    const float top = row * step;
    const float bottom = top + row_height;
    float scroll = std::clamp(current_scroll, 0.0f, limit);
    if (top < scroll) {
        scroll = top;
    } else if (bottom > scroll + view_height) {
        scroll = bottom - view_height;
    }
    return std::clamp(scroll, 0.0f, limit);
}

RectF HoverPlayButton(const IslandMetrics& metrics) {
    const float size = 32.0f;
    const float right = metric::kWindowPad + metrics.width - 13.0f;
    const float top = metric::kWindowPad + (metrics.height - size) * 0.5f;
    return {right - size, top, right, top + size};
}

RECT ComputeIslandWindowRect(const RECT& monitor_bounds,
                             int taskbar_inset_px,
                             unsigned dpi,
                             const IslandMetrics& metrics,
                             float dock_hidden) {
    const float scale = static_cast<float>(dpi > 0 ? dpi : 96) / 96.0f;
    const int width_px = std::max(1, static_cast<int>(std::lround(
                                        (metrics.width + metric::kWindowPad * 2.0f) * scale)));
    const int height_px = std::max(1, static_cast<int>(std::lround(
                                         (metrics.height + metric::kWindowPad * 2.0f) * scale)));
    const int x = monitor_bounds.left +
                  (monitor_bounds.right - monitor_bounds.left - width_px) / 2;
    const int base_y = monitor_bounds.top + std::max(0, taskbar_inset_px) +
                       static_cast<int>(std::lround(metric::kIslandTop * scale));
    // 自动隐藏：按同一进度把窗口上移，最终只把顶端一条玻璃边缘留在屏幕内
    const int strip_px =
        std::max(1, static_cast<int>(std::lround(metric::kIslandDockStripDip * scale)));
    const float hidden = std::clamp(dock_hidden, 0.0f, 1.0f);
    const int hidden_shift = static_cast<int>(std::lround(
        hidden * static_cast<float>(base_y - monitor_bounds.top + height_px - strip_px)));
    const int y = base_y - hidden_shift;
    return RECT{x, y, x + width_px, y + height_px};
}

PeekMediaLayout ComputePeekMediaLayout(float t,
                                       float layout_width,
                                       float content_height) {
    // 身份槽与媒体条左轴的固定刻度：槽位与标题间距、标题右留白与控件内缩；
    // 常驻端与速览端取同一组端点，形变即插值。
    constexpr float kTextGap = 12.0f;
    constexpr float kTitleRightGap = 37.0f;
    constexpr float kPlayButtonRightGap = 58.0f;
    constexpr float kProgressInset = 16.0f;
    constexpr float kProgressAboveBottom = 4.5f;
    constexpr float kMinTitleSpan = 8.0f;

    PeekMediaLayout layout;
    const float unit = std::clamp(t, 0.0f, 1.0f);
    const float width = std::max(0.0f, layout_width);
    const float height = std::max(0.0f, content_height);
    const float pad = metric::kWindowPad;
    const float center_y = pad + height * 0.5f;

    // 身份槽与绘制共用同一纯函数：封面接管槽位时几何不变，
    // 标题左轴固定贴在槽位右侧，不随封面出现或消失移动
    const PeekBrandLayout brand = ComputePeekBrandLayout(unit);
    const float text_left = brand.x + brand.size + kTextGap;
    const float text_right =
        std::min(pad + metric::kIslandPeekW - kPlayButtonRightGap,
                 pad + width - kTitleRightGap);
    const float title_span = std::max(kMinTitleSpan, text_right - text_left);
    const float title_top = center_y - (9.0f + (18.0f - 9.0f) * unit);
    const float title_bottom = center_y + (9.0f + (0.0f - 9.0f) * unit);
    layout.title = {text_left, title_top, text_left + title_span, title_bottom};
    layout.subtitle = {text_left, center_y, text_left + title_span, center_y + 14.0f};

    // 频谱指示的包围盒与绘制层同一尺寸（18.3 × 13.4）：
    // 中心内收到离右端 21dip，右侧留白接近两个胶囊圆角的三分之一，不再贴弧线
    const float indicator_center = pad + width - 21.0f;
    layout.indicator = {indicator_center - 9.15f, center_y - 6.7f,
                        indicator_center + 9.15f, center_y + 6.7f};
    layout.play_button = HoverPlayButton(MetricsFor(IslandState::Peek));

    const float bar_left = pad + kProgressInset;
    const float bar_right =
        std::min(pad + metric::kIslandPeekW - kProgressInset, pad + width - kProgressInset);
    const float bar_y = pad + height - kProgressAboveBottom;
    layout.progress = {bar_left, bar_y, bar_right, bar_y + 1.5f};

    // 滚动窗口由两侧实体界定：进场贴住频谱指示或播放键的左缘、退场贴住身份槽右缘，
    // 两端由合成器固定淡出收束，窗口内不存在二值裁切线
    const float marquee_left = brand.x + brand.size;
    const float marquee_right = std::min(layout.indicator.left, layout.play_button.left);
    layout.marquee = {marquee_left, layout.title.top, marquee_right, layout.title.bottom};
    layout.marquee_lead = layout.title.left - marquee_left;
    return layout;
}

bool MarqueeStripTracksDock(float dock_hidden) {
    return dock_hidden < kDockTitleHiddenProgress;
}

float PeekTitleFadeDip(float viewport_span) {
    constexpr float kFadeMax = 10.0f;
    constexpr float kFadeRatio = 0.30f;
    if (!(viewport_span > 0.0f)) {
        return 0.0f;
    }
    return std::min(kFadeMax, viewport_span * kFadeRatio);
}

PeekMorphTitleAlphas ComputePeekMorphTitleAlphas(float title_width,
                                                 float static_span,
                                                 float compact_span,
                                                 float peek_span) {
    constexpr float kCrossfadeDip = 20.0f;
    PeekMorphTitleAlphas result;
    const float compact = std::max(0.0f, compact_span);
    const float peek = std::max(compact, peek_span);
    if (!(title_width > 0.0f) || title_width <= compact + 1.0f) {
        // 胶囊就能完整放下：不需要滚动副本，始终由完整标题承担
        result.scroll = 0.0f;
        result.full = 1.0f;
        return result;
    }
    if (title_width > peek + 1.0f) {
        // 速览仍放不下：保持滚动，不淡入完整标题
        return result;
    }
    result.settling = true;
    // 在标题带还差 20dip 才能放下时开始交叉淡化：副本在这 20dip 内淡出，
    // 起点完整标题淡入；到真正放下时完整标题已就位，溢出翻转不会跳字。
    // 过渡前期完整标题尾部落在视口右端淡出层内，随标题带变宽自然露出实心区。
    const float fade_start = title_width - kCrossfadeDip;
    if (static_span <= fade_start) {
        return result;
    }
    const float fit = std::clamp((static_span - fade_start) / kCrossfadeDip, 0.0f, 1.0f);
    const float smooth = fit * fit * (3.0f - 2.0f * fit);
    result.scroll = 1.0f - smooth;
    result.full = smooth;
    return result;
}

bool MarqueeStripOwnsTitle(bool overflow,
                           bool animations_enabled,
                           bool stable_presentation,
                           bool strip_ready) {
    return overflow && animations_enabled && stable_presentation && strip_ready;
}

bool MarqueeTitleOverflows(float measured_width, float static_span) {
    return measured_width > std::max(0.0f, static_span) + 1.0f;
}

float MediaPresenceAlpha(float presence, bool handoff) {
    const float unit = std::clamp(presence, 0.0f, 1.0f);
    if (handoff) {
        // 旧内容在 0.34 之前退场完毕，媒体内容从 0.40 开始入场
        return SmoothStep(0.40f, 0.96f, unit);
    }
    // 胶囊没有旧内容：媒体直接淡入，不等待交接窗口
    return SmoothStep(0.0f, 0.82f, unit);
}

float AmbientPresenceAlpha(float presence) {
    const float unit = std::clamp(presence, 0.0f, 1.0f);
    return 1.0f - SmoothStep(0.0f, 0.34f, unit);
}

float MediaSwapOutAlpha(float swap) {
    const float unit = std::clamp(swap, 0.0f, 1.0f);
    return 1.0f - SmoothStep(0.0f, 0.42f, unit);
}

float MediaSwapInAlpha(float swap) {
    const float unit = std::clamp(swap, 0.0f, 1.0f);
    return SmoothStep(0.42f, 1.0f, unit);
}

IdleHideDecision EvaluateIdleHide(bool media_playing,
                                  bool can_auto_hide,
                                  bool already_hidden,
                                  double idle_seconds) {
    IdleHideDecision decision;
    if (media_playing) {
        // 播放期常驻：不收起，同时让闲置期保持归零，暂停后重新获得完整阈值
        decision.reset_idle = true;
        return decision;
    }
    if (!can_auto_hide) {
        decision.reset_idle = true;
        return decision;
    }
    if (already_hidden) {
        // 已经处于边缘条：不重复收起，也不推进闲置期
        return decision;
    }
    const double limit = static_cast<double>(island_timing::kAutoHideMs) / 1000.0;
    decision.hide = idle_seconds >= limit;
    return decision;
}

RectF ScreenshotThumbRect(const RectF& row) {
    return {row.left + 8.0f, row.top + 8.0f, row.left + 96.0f, row.bottom - 8.0f};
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
        case Kind::ClipboardRow:
        case Kind::ScreenshotRow:
        case Kind::ScreenshotImage:
        case Kind::FileCell:
            return true;
        default:
            return false;
    }
}

bool IslandHit::scrollable() const {
    return kind == Kind::ClipboardRow || kind == Kind::ScreenshotRow ||
           kind == Kind::ScreenshotImage || kind == Kind::FileCell ||
           kind == Kind::ContentSurface;
}

bool ShellBlankContains(const IslandLayout& layout, float radius, float x, float y) {
    if (!RoundedRectContains(layout.content, radius, x, y)) {
        // 内边距环与圆角衬边：窗口矩形内、圆角内容之外
        return true;
    }
    // 页签带内页签行两侧的留白；页签之间的缝隙属于控件邻接带，归内容表面
    const float band_top = layout.content.top + kTabTop;
    const float band_bottom = band_top + kTabH;
    if (y < band_top || y > band_bottom) {
        return false;
    }
    return x < layout.segmented.left || x > layout.segmented.right;
}

IslandHit HitTestIsland(const IslandHitInput& input) {
    const IslandMetrics metrics = input.metrics_valid ? input.metrics : MetricsFor(input.state);
    const IslandLayout layout = ComputeLayout(input.state, input.tab, metrics.width,
                                              metrics.height, input.file_count);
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
    // 页签之间的缝隙属于控件邻接带：不做关闭意图，避免点偏一点就收起面板
    if (Contains(layout.segmented, input.x, input.y)) {
        return MakeHit(IslandHit::Kind::ContentSurface, -1, false);
    }
    if (ShellBlankContains(layout, metrics.radius, input.x, input.y)) {
        return MakeHit(IslandHit::Kind::ShellBlank, -1, false);
    }

    if (input.tab == IslandTab::Media) {
        if (!input.media_available) {
            // 空态整页是内容表面：看着像内容，点击不得收起面板
            return MakeHit(IslandHit::Kind::ContentSurface, -1, false);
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
        return MakeHit(IslandHit::Kind::ContentSurface, -1, false);
    }

    if (!Contains(layout.list, input.x, input.y)) {
        // 页签带与列表之间的留白、以及列表以外的面板区域都是内容表面
        return MakeHit(IslandHit::Kind::ContentSurface, -1, false);
    }

    if (input.tab == IslandTab::Files && input.file_count <= 0 &&
        layout.drop_zone.width() > 0.0f &&
        Contains(layout.drop_zone, input.x, input.y)) {
        // 空暂存区是可投放表面而不是留白：点击不应关闭面板
        return MakeHit(IslandHit::Kind::DropZone, -1, false);
    }

    if (input.tab == IslandTab::Clipboard) {
        const int row = RowIndexAt(layout, input.y, input.scroll, input.clipboard_count);
        if (row >= 0) {
            // 整张卡片都是复制目标，行内不再有按钮
            return MakeHit(IslandHit::Kind::ClipboardRow, row);
        }
        return MakeHit(IslandHit::Kind::ContentSurface, -1, false);
    }

    if (input.tab == IslandTab::Screenshots) {
        const int row = RowIndexAt(layout, input.y, input.scroll, input.screenshot_count);
        if (row >= 0) {
            const RectF row_rect = ListRowRect(layout, row, input.scroll);
            if (Contains(ScreenshotThumbRect(row_rect), input.x, input.y)) {
                return MakeHit(IslandHit::Kind::ScreenshotImage, row);
            }
            return MakeHit(IslandHit::Kind::ScreenshotRow, row);
        }
        return MakeHit(IslandHit::Kind::ContentSurface, -1, false);
    }

    const int cell = GridIndexAt(layout, input.x, input.y, input.scroll, input.file_count);
    if (cell >= 0) {
        return MakeHit(IslandHit::Kind::FileCell, cell);
    }
    return MakeHit(IslandHit::Kind::ContentSurface, -1, false);
}

RowDragIntent ClassifyRowDrag(float dx,
                              float dy,
                              bool pointer_outside,
                              float outside_extra,
                              bool scrolling) {
    if (scrolling) {
        // 滚动中把指针拖出面板并继续外移：外拖意图成立，转入拖出；
        // 面板内始终继续滚动，纵向摆动手腕不会劫持成 OLE 拖拽
        return pointer_outside &&
                       outside_extra > metric::kIslandDragOutOutsideExtraDip
                   ? RowDragIntent::DragOut
                   : RowDragIntent::Scroll;
    }
    if (pointer_outside) {
        const float travel = std::sqrt(dx * dx + dy * dy);
        if (travel > metric::kIslandDragOutTravelDip) {
            return RowDragIntent::DragOut;
        }
    }
    if (std::abs(dy) > metric::kIslandDragThresholdDip) {
        return RowDragIntent::Scroll;
    }
    return RowDragIntent::None;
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
