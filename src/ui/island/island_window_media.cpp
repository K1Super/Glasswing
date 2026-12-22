// 灵动岛媒体页绘制职责：封面、曲目信息、进度拖动与传输控制。
#include "ui/island/island_window.h"

#include "platform/media_source.h"
#include "ui/core/painter.h"
#include "ui/island/island_draw_util.h"

#include <algorithm>
#include <cmath>

namespace gw {
using namespace island_draw;

void IslandWindow::DrawArtworkNote(Painter& painter, const RectF& rect, float alpha) {
    // 缺封面占位：双联音符纯笔画，不使用品牌几何，也不引入位图资源
    const float side = std::min(rect.width(), rect.height());
    if (side <= 8.0f || alpha <= 0.004f) {
        return;
    }
    const float note = side * 0.42f;
    const float left = (rect.left + rect.right) * 0.5f - note * 0.5f;
    const float top = (rect.top + rect.bottom) * 0.5f - note * 0.5f;
    const D2D1_COLOR_F ink = WithAlpha(island_.text_tertiary, 0.55f * alpha);
    const float stroke = std::max(1.2f, note * 0.055f);
    const float head_rx = note * 0.155f;
    const float head_ry = head_rx * 0.78f;
    const float head_y = top + note * 0.74f;
    const float left_head_x = left + note * 0.26f;
    const float right_head_x = left + note * 0.68f;
    const float stem_left_x = left_head_x + head_rx * 0.82f;
    const float stem_right_x = right_head_x + head_rx * 0.82f;
    const float stem_top = top + note * 0.20f;
    painter.DrawLine(stem_left_x, stem_top, stem_left_x, head_y, ink, stroke);
    painter.DrawLine(stem_right_x, stem_top, stem_right_x, head_y, ink, stroke);
    painter.FillEllipse(left_head_x, head_y, head_rx, head_ry, ink);
    painter.FillEllipse(right_head_x, head_y, head_rx, head_ry, ink);
    // 符杠：一条加粗横线把两根符干连成双联音符
    painter.DrawLine(stem_left_x, stem_top, stem_right_x, stem_top, ink, stroke * 2.2f);
}

void IslandWindow::DrawMedia(Painter& painter, const IslandLayout& layout) {
    const MediaSnapshot* snapshot = MediaNow();
    if (snapshot == nullptr || !snapshot->available) {
        DrawEmptyMedia(painter, layout);
        return;
    }

    if (snapshot->artwork) {
        painter.DrawImage(snapshot->artwork, layout.art, 1.0f, 14.0f);
    } else {
        painter.FillRounded(layout.art, 14.0f, island_.fill);
        DrawArtworkNote(painter, layout.art, 1.0f);
    }

    painter.DrawText(snapshot->title.empty() ? L"未知曲目" : snapshot->title,
                     TextStyle::Title2, island_.text_primary, layout.title,
                     DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    painter.DrawText(MediaSecondaryLabel(snapshot->artist, snapshot->source_app),
                     TextStyle::Body, island_.text_secondary, layout.artist,
                     DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    painter.DrawText(DisplayPlaying() ? L"正在播放" : L"已暂停", TextStyle::Caption,
                     island_.text_tertiary, layout.meta, DWRITE_TEXT_ALIGNMENT_LEADING,
                     DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

    const double duration = snapshot->duration_seconds;
    const double position = DisplayPosition();
    const float fraction =
        duration > 0.0 ? static_cast<float>(std::clamp(position / duration, 0.0, 1.0)) : 0.0f;
    const bool active = seeking_ || hover_.Alpha(13) > 0.05f;
    // 极简进度条：固定 3dip 中性细条，填充为纯白，不使用渐变与装饰
    constexpr float kTrackThickness = 3.0f;
    const float center_y = (layout.progress_track.top + layout.progress_track.bottom) * 0.5f;
    const RectF track{layout.progress_track.left, center_y - kTrackThickness * 0.5f,
                      layout.progress_track.right, center_y + kTrackThickness * 0.5f};
    painter.FillRounded(track, kTrackThickness * 0.5f,
                        WithAlpha(island_.text_primary, 0.14f));
    if (fraction > 0.0f) {
        const float fill_right = track.left + track.width() * fraction;
        if (fill_right - track.left > 0.75f) {
            painter.FillRounded({track.left, track.top, fill_right, track.bottom},
                                kTrackThickness * 0.5f,
                                WithAlpha(island_.text_primary, 0.88f));
        }
    }
    if (active) {
        const float thumb_x = track.left + track.width() * fraction;
        painter.FillEllipse(thumb_x, center_y, 3.5f, 3.5f, island_.text_primary);
    }

    const float label_top = layout.progress_track.bottom + 4.0f;
    const D2D1_COLOR_F time_color =
        active ? island_.text_secondary : island_.text_tertiary;
    painter.DrawText(FormatDuration(position), TextStyle::Micro, time_color,
                     {layout.progress_track.left, label_top, layout.progress_track.right,
                      label_top + 16.0f},
                     DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    painter.DrawText(L"-" + FormatDuration(std::max(0.0, duration - position)),
                     TextStyle::Micro, time_color,
                     {layout.progress_track.left, label_top, layout.progress_track.right,
                      label_top + 16.0f},
                     DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

    const float play_center_x = (layout.play.left + layout.play.right) * 0.5f;
    const float play_center_y = (layout.play.top + layout.play.bottom) * 0.5f;
    const bool play_pressed = IsPressed(IslandHit{IslandHit::Kind::Play, -1, true});
    const float play_hover = hover_.Alpha(11);
    D2D1_COLOR_F play_fill = island_.fill;
    if (play_pressed) {
        play_fill = island_.fill_strong;
    } else if (play_hover > 0.05f) {
        play_fill = MixColor(island_.fill, island_.fill_strong, play_hover);
    }
    painter.FillEllipse(play_center_x, play_center_y, 21.0f, 21.0f, play_fill);
    DrawPlayGlyph(painter, layout.play, DisplayPlaying(),
                  snapshot->can_toggle ? island_.text_primary
                                       : WithAlpha(island_.text_tertiary, 0.5f),
                  1.0f);

    const bool previous_pressed =
        IsPressed(IslandHit{IslandHit::Kind::Previous, -1, true});
    const float previous_hover = hover_.Alpha(10);
    if (previous_pressed) {
        painter.FillEllipse((layout.previous.left + layout.previous.right) * 0.5f,
                            (layout.previous.top + layout.previous.bottom) * 0.5f, 18.0f,
                            18.0f, island_.fill_strong);
    } else if (previous_hover > 0.02f) {
        painter.FillEllipse((layout.previous.left + layout.previous.right) * 0.5f,
                            (layout.previous.top + layout.previous.bottom) * 0.5f, 18.0f,
                            18.0f, ScaleAlpha(island_.fill, previous_hover));
    }
    DrawSkipGlyph(painter, layout.previous, false,
                  snapshot->can_previous ? island_.text_primary
                                         : WithAlpha(island_.text_tertiary, 0.4f));

    const bool next_pressed = IsPressed(IslandHit{IslandHit::Kind::Next, -1, true});
    const float next_hover = hover_.Alpha(12);
    if (next_pressed) {
        painter.FillEllipse((layout.next.left + layout.next.right) * 0.5f,
                            (layout.next.top + layout.next.bottom) * 0.5f, 18.0f, 18.0f,
                            island_.fill_strong);
    } else if (next_hover > 0.02f) {
        painter.FillEllipse((layout.next.left + layout.next.right) * 0.5f,
                            (layout.next.top + layout.next.bottom) * 0.5f, 18.0f, 18.0f,
                            ScaleAlpha(island_.fill, next_hover));
    }
    DrawSkipGlyph(painter, layout.next, true,
                  snapshot->can_next ? island_.text_primary
                                     : WithAlpha(island_.text_tertiary, 0.4f));
}

}  // namespace gw
