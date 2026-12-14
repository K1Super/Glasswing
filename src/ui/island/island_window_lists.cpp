// 灵动岛列表绘制职责：剪贴板与暂存页的行、空态、拖放提示与清空确认。
#include "ui/island/island_window.h"

#include "platform/file_status.h"
#include "platform/shell_icon.h"
#include "ui/core/frame_clock.h"
#include "ui/core/painter.h"
#include "ui/island/island_draw_util.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

using namespace island_draw;

// 清空按钮的两步确认：悬停底色、按下底色与剩余时间进度线都不改变文字语义
void DrawClearButton(Painter& painter,
                     const RectF& rect,
                     bool armed,
                     float arm_fraction,
                     float hover_alpha,
                     bool pressed,
                     const IslandPalette& island) {
    if (rect.width() <= 0.0f) {
        return;
    }
    if (pressed) {
        painter.FillRounded(rect, 6.0f, island.fill_strong);
    } else if (hover_alpha > 0.01f) {
        painter.FillRounded(rect, 6.0f, ScaleAlpha(island.fill, hover_alpha));
    }
    painter.DrawText(armed ? L"确认清空" : L"清空",
                     armed ? TextStyle::CaptionStrong : TextStyle::Caption, island.danger,
                     rect, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (armed && arm_fraction > 0.0f) {
        const float width = rect.width() * std::clamp(arm_fraction, 0.0f, 1.0f);
        painter.FillRounded({rect.left, rect.bottom - 1.5f, rect.left + width, rect.bottom},
                            0.75f, WithAlpha(island.danger, 0.72f));
    }
}

float ClearArmFraction(double armed_until) {
    if (armed_until <= 0.0) {
        return 0.0f;
    }
    const double remaining = armed_until - AnimationClockSeconds();
    return static_cast<float>(std::clamp(remaining / island_timing::kClearArmSeconds, 0.0, 1.0));
}

}  // namespace

void IslandWindow::DrawClipboard(Painter& painter, const IslandLayout& layout) {
    const auto& entries = clipboard_.entries();
    const RectF header{layout.list.left, layout.list.top - 26.0f, layout.list.right,
                       layout.list.top - 4.0f};
    painter.DrawText(L"最近复制", TextStyle::Caption, island_.text_tertiary, header,
                     DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (!entries.empty()) {
        DrawClearButton(painter, layout.clear_button, clipboard_clear_armed_,
                        ClearArmFraction(clipboard_clear_armed_ ? clear_armed_until_ : 0.0),
                        hover_.Alpha(20),
                        IsPressed(IslandHit{IslandHit::Kind::Clear, -1, true}), island_);
    }

    if (entries.empty()) {
        const float cx = (layout.list.left + layout.list.right) * 0.5f;
        const float cy = (layout.list.top + layout.list.bottom) * 0.5f;
        const RectF outline{cx - 12.0f, cy - 44.0f, cx + 12.0f, cy - 16.0f};
        painter.DrawRoundedHairline(outline, 3.0f, WithAlpha(island_.text_tertiary, 0.6f));
        painter.FillRounded({cx - 5.0f, cy - 48.0f, cx + 5.0f, cy - 42.0f}, 1.5f,
                            WithAlpha(island_.text_tertiary, 0.6f));
        painter.DrawText(L"复制的内容会出现在这里", TextStyle::Body, island_.text_secondary,
                         {layout.list.left, cy - 2.0f, layout.list.right, cy + 22.0f},
                         DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        painter.DrawText(L"支持文本、图片与文件", TextStyle::Micro, island_.text_tertiary,
                         {layout.list.left, cy + 22.0f, layout.list.right, cy + 40.0f},
                         DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    painter.PushRoundedClip(layout.list, 10.0f);
    const float step = layout.row_height + 4.0f;
    const int first = std::max(0, static_cast<int>(clipboard_scroll_ / step) - 1);
    const int last = std::min(static_cast<int>(entries.size()),
                              first + layout.visible_rows + 2);
    for (int index = first; index < last; ++index) {
        const ClipEntry& entry = entries[static_cast<size_t>(index)];
        const RectF row = ListRowRect(layout, index, clipboard_scroll_);
        if (row.bottom < layout.list.top || row.top > layout.list.bottom) {
            continue;
        }
        const bool hovered = hover_row_ == index;
        const bool pressed =
            IsPressed(IslandHit{IslandHit::Kind::ClipboardRow, index, true});
        const float hover_alpha = hover_.Alpha(100 + index);
        if (pressed) {
            painter.FillRounded(row, 8.0f, island_.fill_strong);
        } else if (hovered) {
            painter.FillRounded(row, 8.0f, ScaleAlpha(island_.fill, 0.8f));
        } else if (hover_alpha > 0.01f) {
            painter.FillRounded(row, 8.0f, ScaleAlpha(island_.fill, hover_alpha));
        }

        const bool image_row = entry.kind == ClipKind::Image && entry.thumbnail;
        // 列表行不再绘制类型图标；只有真实图片条目保留缩略图作为内容预览
        float text_left = row.left + 14.0f;
        if (image_row) {
            const RectF thumb{row.left + 8.0f, row.top + 8.0f, row.left + 64.0f,
                              row.bottom - 8.0f};
            painter.FillRounded(thumb, 8.0f, island_.fill);
            painter.DrawImage(entry.thumbnail, thumb, 1.0f, 8.0f);
            text_left = row.left + 72.0f;
        }

        std::wstring meta;
        switch (entry.kind) {
            case ClipKind::Text:
                meta = L"文本";
                break;
            case ClipKind::Image:
                meta = L"图片";
                break;
            case ClipKind::Files:
                meta = entry.files.size() > 1
                           ? L"文件 · " + std::to_wstring(entry.files.size()) + L" 项"
                           : L"文件";
                break;
        }
        // 时间并入副行，右侧只保留复制反馈，不再与内容争抢视线
        meta += L" · " + FormatClock(entry.timestamp_ms);

        const float text_right = row.right - 68.0f;
        painter.DrawText(entry.preview, TextStyle::Body, island_.text_primary,
                         {text_left, row.top + 6.0f, text_right, row.top + 30.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                         true);
        painter.DrawText(meta, TextStyle::Micro, island_.text_tertiary,
                         {text_left, row.top + 30.0f, text_right, row.bottom - 6.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        const bool copied = entry.id == copied_id_;
        const RectF action_rect{row.right - 64.0f, row.top + 18.0f, row.right - 12.0f,
                                row.bottom - 18.0f};
        if (copied) {
            painter.DrawText(L"已复制", TextStyle::MicroStrong, island_.success, action_rect,
                             DWRITE_TEXT_ALIGNMENT_TRAILING,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else if (hovered) {
            painter.DrawText(L"复制", TextStyle::MicroStrong, island_.text_secondary,
                             action_rect, DWRITE_TEXT_ALIGNMENT_TRAILING,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
    painter.PopRoundedClip();
}

void IslandWindow::DrawFileRowIcon(Painter& painter,
                                   const std::wstring& path,
                                   const RectF& rect) {
    const ImageRef icon = icons_.Peek(IconKey(path, L"", 48));
    if (icon) {
        painter.DrawImage(icon, rect, 1.0f, 0.0f);
        return;
    }
    // 绘制只读后台缓存：文件系统查询绝不在界面线程执行
    const bool folder = file_status_.Peek(path) == FileStatusCache::State::Folder;
    const D2D1_COLOR_F color = WithAlpha(island_.text_tertiary, 0.9f);
    if (folder) {
        const float cx = (rect.left + rect.right) * 0.5f;
        const float cy = (rect.top + rect.bottom) * 0.5f;
        painter.FillRounded({cx - 9.0f, cy - 8.0f, cx - 1.0f, cy - 3.0f}, 1.0f, color);
        painter.FillRounded({cx - 9.0f, cy - 5.0f, cx + 9.0f, cy + 8.0f}, 2.0f, color);
        return;
    }
    const RectF page{rect.left + 7.0f, rect.top + 4.0f, rect.right - 7.0f, rect.bottom - 4.0f};
    painter.DrawRoundedHairline(page, 2.0f, color, 1.0f);
    painter.DrawLine(page.left + 4.0f, page.top + 8.0f, page.right - 4.0f, page.top + 8.0f,
                     color, 1.0f);
    painter.DrawLine(page.left + 4.0f, page.top + 12.0f, page.right - 6.0f, page.top + 12.0f,
                     color, 1.0f);
}

void IslandWindow::DrawFiles(Painter& painter, const IslandLayout& layout) {
    const auto& files = staging_.items();
    const RectF header{layout.list.left, layout.list.top - 26.0f, layout.list.right,
                       layout.list.top - 4.0f};
    if (drop_active_ && drop_acceptable_) {
        painter.DrawText(
            L"松开以暂存 " + std::to_wstring(drop_paths_.size()) + L" 个项目",
            TextStyle::CaptionStrong, island_.text_primary, header,
            DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    } else {
        painter.DrawText(L"暂存文件", TextStyle::Caption, island_.text_tertiary, header,
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        if (!files.empty()) {
            painter.DrawText(std::to_wstring(files.size()) + L" 个", TextStyle::Micro,
                             island_.text_tertiary,
                             {layout.list.left + 54.0f, header.top, layout.list.left + 120.0f,
                              header.bottom},
                             DWRITE_TEXT_ALIGNMENT_LEADING,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            DrawClearButton(
                painter, layout.clear_button, files_clear_armed_,
                ClearArmFraction(files_clear_armed_ ? clear_armed_until_ : 0.0),
                hover_.Alpha(21), IsPressed(IslandHit{IslandHit::Kind::Clear, -1, true}),
                island_);
        }
    }

    if (files.empty() || layout.drop_zone.width() > 0.0f) {
        const bool empty = files.empty();
        RectF zone = empty ? layout.drop_zone : layout.list;
        if (empty) {
            painter.FillRounded(zone, 14.0f,
                                drop_active_ && drop_acceptable_
                                    ? WithAlpha(island_.text_primary, 0.07f)
                                    : WithAlpha(island_.text_primary, 0.035f));
            painter.DrawRoundedHairline(zone, 14.0f,
                                        drop_active_ && drop_acceptable_
                                            ? WithAlpha(island_.text_primary, 0.30f)
                                            : WithAlpha(island_.text_primary, 0.10f));
            const float cx = (zone.left + zone.right) * 0.5f;
            const float cy = (zone.top + zone.bottom) * 0.5f;
            painter.DrawLine(cx, cy - 38.0f, cx, cy - 18.0f,
                             WithAlpha(island_.text_secondary, 0.85f), 1.5f);
            painter.DrawLine(cx - 6.0f, cy - 24.0f, cx, cy - 18.0f,
                             WithAlpha(island_.text_secondary, 0.85f), 1.5f);
            painter.DrawLine(cx + 6.0f, cy - 24.0f, cx, cy - 18.0f,
                             WithAlpha(island_.text_secondary, 0.85f), 1.5f);
            painter.DrawLine(cx - 12.0f, cy - 14.0f, cx + 12.0f, cy - 14.0f,
                             WithAlpha(island_.text_secondary, 0.85f), 1.5f);
            painter.DrawText(L"拖入文件暂存", TextStyle::BodyStrong, island_.text_primary,
                             {zone.left, cy - 2.0f, zone.right, cy + 22.0f},
                             DWRITE_TEXT_ALIGNMENT_CENTER,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            painter.DrawText(L"仅记录路径，不复制文件", TextStyle::Micro, island_.text_tertiary,
                             {zone.left, cy + 22.0f, zone.right, cy + 40.0f},
                             DWRITE_TEXT_ALIGNMENT_CENTER,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            return;
        }
    }

    if (drop_active_ && drop_acceptable_) {
        painter.FillRounded(layout.list, 10.0f, WithAlpha(island_.text_primary, 0.04f));
        painter.DrawRoundedHairline(layout.list, 10.0f,
                                    WithAlpha(island_.text_primary, 0.28f));
    }

    painter.PushRoundedClip(layout.list, 10.0f);
    const float step = layout.row_height + 4.0f;
    const int first = std::max(0, static_cast<int>(files_scroll_ / step) - 1);
    const int last = std::min(static_cast<int>(files.size()),
                              first + layout.visible_rows + 2);
    for (int index = first; index < last; ++index) {
        const std::wstring& path = files[static_cast<size_t>(index)];
        const RectF row = ListRowRect(layout, index, files_scroll_);
        if (row.bottom < layout.list.top || row.top > layout.list.bottom) {
            continue;
        }
        const bool hovered = hover_row_ == index;
        const bool row_pressed = IsPressed(IslandHit{IslandHit::Kind::FileRow, index, true});
        const float hover_alpha = hover_.Alpha(200 + index);
        const bool selected = selected_file_ == path;
        if (row_pressed) {
            painter.FillRounded(row, 8.0f, island_.fill_strong);
        } else if (selected) {
            painter.FillRounded(row, 8.0f, ScaleAlpha(island_.fill, 0.8f));
        } else if (hovered) {
            painter.FillRounded(row, 8.0f, ScaleAlpha(island_.fill, 0.65f));
        } else if (hover_alpha > 0.01f) {
            painter.FillRounded(row, 8.0f, ScaleAlpha(island_.fill, hover_alpha));
        }

        const RectF icon_rect{row.left + 10.0f, row.top + 13.0f, row.left + 36.0f,
                              row.bottom - 13.0f};
        DrawFileRowIcon(painter, path, icon_rect);

        const FileStatusCache::State state = file_status_.Peek(path);
        const bool missing = state == FileStatusCache::State::Missing;
        const bool folder = state == FileStatusCache::State::Folder;
        const bool actions_visible = hovered;
        const float name_right = row.right - (actions_visible ? 104.0f : 12.0f);
        painter.DrawText(FileDisplayName(path), TextStyle::Body,
                         missing ? island_.text_secondary : island_.text_primary,
                         {row.left + 46.0f, row.top + 8.0f, name_right, row.top + 32.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                         true);
        painter.DrawText(missing ? L"文件已移动或删除" : (folder ? L"文件夹" : L"文件"),
                         TextStyle::Micro,
                         missing ? island_.danger : island_.text_tertiary,
                         {row.left + 46.0f, row.top + 30.0f, name_right, row.bottom - 6.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        if (actions_visible) {
            const RectF show = FileShowRect(row);
            const RectF remove = FileRemoveRect(row);
            const bool show_pressed =
                IsPressed(IslandHit{IslandHit::Kind::FileShow, index, true});
            const bool remove_pressed =
                IsPressed(IslandHit{IslandHit::Kind::FileRemove, index, true});
            if (show_pressed) {
                painter.FillRounded(show, 6.0f, island_.fill_strong);
            } else if (hover_.Alpha(300 + index) > 0.01f) {
                painter.FillRounded(show, 6.0f,
                                    ScaleAlpha(island_.fill, hover_.Alpha(300 + index)));
            }
            if (remove_pressed) {
                painter.FillRounded(remove, 6.0f, island_.fill_strong);
            } else if (hover_.Alpha(400 + index) > 0.01f) {
                painter.FillRounded(remove, 6.0f,
                                    ScaleAlpha(island_.fill, hover_.Alpha(400 + index)));
            }
            painter.DrawText(L"显示", TextStyle::MicroStrong, island_.text_secondary, show,
                             DWRITE_TEXT_ALIGNMENT_CENTER,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            painter.DrawText(L"移除", TextStyle::MicroStrong, island_.danger, remove,
                             DWRITE_TEXT_ALIGNMENT_CENTER,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
    painter.PopRoundedClip();
}

}  // namespace gw
