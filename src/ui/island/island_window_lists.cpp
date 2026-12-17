// 灵动岛列表绘制职责：剪贴板与暂存页的行、空态、拖放提示与清空入口。
#include "ui/island/island_window.h"

#include "platform/file_status.h"
#include "platform/shell_icon.h"
#include "ui/core/painter.h"
#include "ui/island/island_draw_util.h"

#include <algorithm>

namespace gw {
namespace {

using namespace island_draw;

void DrawClearButton(Painter& painter,
                     const RectF& rect,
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
    painter.DrawText(L"清空", TextStyle::Caption, island.danger, rect,
                     DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

// 位图按比例适配到目标框：截图画幅差异极大，直接拉伸会破坏内容比例
RectF FitImageRect(const ImageRef& image, const RectF& box) {
    if (!image || image->width <= 0 || image->height <= 0 || box.width() <= 0.0f ||
        box.height() <= 0.0f) {
        return box;
    }
    const float scale = std::min(box.width() / static_cast<float>(image->width),
                                 box.height() / static_cast<float>(image->height));
    const float width = static_cast<float>(image->width) * scale;
    const float height = static_cast<float>(image->height) * scale;
    const float left = box.left + (box.width() - width) * 0.5f;
    const float top = box.top + (box.height() - height) * 0.5f;
    return {left, top, left + width, top + height};
}

// 取景框笔画：四角折线，无底色、无装饰块，与页签图标同源
void DrawCaptureGlyph(Painter& painter, const RectF& box, const D2D1_COLOR_F& color) {
    const float x = box.left;
    const float y = box.top;
    const float width = box.width();
    const float height = box.height();
    const float arm = std::min(8.0f, std::min(width, height) * 0.28f);
    painter.DrawLine(x, y + arm, x, y, color, 1.2f);
    painter.DrawLine(x, y, x + arm, y, color, 1.2f);
    painter.DrawLine(x + width - arm, y, x + width, y, color, 1.2f);
    painter.DrawLine(x + width, y, x + width, y + arm, color, 1.2f);
    painter.DrawLine(x, y + height - arm, x, y + height, color, 1.2f);
    painter.DrawLine(x, y + height, x + arm, y + height, color, 1.2f);
    painter.DrawLine(x + width - arm, y + height, x + width, y + height, color, 1.2f);
    painter.DrawLine(x + width, y + height - arm, x + width, y + height, color, 1.2f);
}

std::wstring ScreenshotSourceText(const ScreenshotEntry& entry) {
    return entry.meta.source == ScreenshotSource::Folder ? L"截图文件夹" : L"系统截图";
}

std::wstring ScreenshotMetaText(const ScreenshotEntry& entry) {
    std::wstring text = std::to_wstring(entry.meta.width);
    text += L" × ";
    text += std::to_wstring(entry.meta.height);
    text += L" · ";
    text += ScreenshotSourceText(entry);
    return text;
}
// 跨天截图仍需可辨认日期：当天只显示时刻，历史条目补月日
std::wstring ScreenshotClock(std::uint64_t unix_ms) {
    const std::time_t time = static_cast<std::time_t>(unix_ms / 1000ull);
    std::tm local{};
    localtime_s(&local, &time);
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t buffer[32]{};
    if (local.tm_year + 1900 == now.wYear && local.tm_mon + 1 == now.wMonth &&
        local.tm_mday == now.wDay) {
        swprintf_s(buffer, L"%02d:%02d", local.tm_hour, local.tm_min);
    } else {
        swprintf_s(buffer, L"%02d-%02d %02d:%02d", local.tm_mon + 1, local.tm_mday,
                   local.tm_hour, local.tm_min);
    }
    return buffer;
}

}  // namespace

void IslandWindow::DrawClipboard(Painter& painter, const IslandLayout& layout) {
    const auto& entries = clipboard_.entries();
    const RectF header{layout.list.left, layout.list.top - 26.0f, layout.list.right,
                       layout.list.top - 4.0f};
    painter.DrawText(L"最近复制", TextStyle::Caption, island_.text_tertiary, header,
                     DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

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
    const float scroll = scroll_[static_cast<int>(IslandTab::Clipboard)];
    const float step = layout.row_height + 4.0f;
    const int first = std::max(0, static_cast<int>(scroll / step) - 1);
    const int last = std::min(static_cast<int>(entries.size()),
                              first + layout.visible_rows + 2);
    for (int index = first; index < last; ++index) {
        const ClipEntry& entry = entries[static_cast<size_t>(index)];
        const RectF row = ListRowRect(layout, index, scroll);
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
        // 时间并入副行，整张卡片都是复制目标，文字铺满行宽
        meta += L" · " + FormatClock(entry.timestamp_ms);

        const bool copied = entry.id == copied_id_;
        // 行尾固定留出反馈宽度：复制态不改变正文宽度，文字不会横向跳动
        const float text_right = row.right - 74.0f;
        painter.DrawText(entry.preview, TextStyle::Body, island_.text_primary,
                         {text_left, row.top + 6.0f, text_right, row.top + 30.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                         true);
        painter.DrawText(meta, TextStyle::Micro, island_.text_tertiary,
                         {text_left, row.top + 30.0f, text_right, row.bottom - 6.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        if (copied) {
            const RectF feedback{row.right - 68.0f, row.top + 8.0f, row.right - 12.0f,
                                 row.top + 32.0f};
            painter.DrawText(L"已复制", TextStyle::MicroStrong, island_.success, feedback,
                             DWRITE_TEXT_ALIGNMENT_TRAILING,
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
            DrawClearButton(painter, layout.clear_button, hover_.Alpha(21),
                            IsPressed(IslandHit{IslandHit::Kind::Clear, -1, true}), island_);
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
    const float scroll = scroll_[static_cast<int>(IslandTab::Files)];
    const float step = layout.row_height + 4.0f;
    const int first = std::max(0, static_cast<int>(scroll / step) - 1);
    const int last = std::min(static_cast<int>(files.size()),
                              first + layout.visible_rows + 2);
    for (int index = first; index < last; ++index) {
        const std::wstring& path = files[static_cast<size_t>(index)];
        const RectF row = ListRowRect(layout, index, scroll);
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

void IslandWindow::DrawScreenshots(Painter& painter, const IslandLayout& layout) {
    const auto& entries = screenshots_.entries();
    const RectF header{layout.list.left, layout.list.top - 26.0f, layout.list.right,
                       layout.list.top - 4.0f};
    painter.DrawText(L"最近截图", TextStyle::Caption, island_.text_tertiary, header,
                     DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    if (entries.empty()) {
        const float cx = (layout.list.left + layout.list.right) * 0.5f;
        const float cy = (layout.list.top + layout.list.bottom) * 0.5f;
        DrawCaptureGlyph(painter, {cx - 26.0f, cy - 46.0f, cx + 26.0f, cy - 20.0f},
                         WithAlpha(island_.text_tertiary, 0.6f));
        painter.DrawText(L"截图会出现在这里", TextStyle::Body, island_.text_secondary,
                         {layout.list.left, cy - 2.0f, layout.list.right, cy + 22.0f},
                         DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        painter.DrawText(L"Win + Shift + S 或 PrtScn 自动保存", TextStyle::Micro,
                         island_.text_tertiary,
                         {layout.list.left, cy + 22.0f, layout.list.right, cy + 40.0f},
                         DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    painter.PushRoundedClip(layout.list, 10.0f);
    const float scroll = scroll_[static_cast<int>(IslandTab::Screenshots)];
    const float step = layout.row_height + 4.0f;
    const int first = std::max(0, static_cast<int>(scroll / step) - 1);
    const int last = std::min(static_cast<int>(entries.size()),
                              first + layout.visible_rows + 2);
    for (int index = first; index < last; ++index) {
        const ScreenshotEntry& entry = entries[static_cast<size_t>(index)];
        const RectF row = ListRowRect(layout, index, scroll);
        if (row.bottom < layout.list.top || row.top > layout.list.bottom) {
            continue;
        }
        const bool hovered = hover_row_ == index;
        const bool row_pressed =
            IsPressed(IslandHit{IslandHit::Kind::ScreenshotRow, index, true});
        const bool image_pressed =
            IsPressed(IslandHit{IslandHit::Kind::ScreenshotImage, index, true});
        const float hover_alpha = hover_.Alpha(800 + index);
        if (row_pressed || image_pressed) {
            painter.FillRounded(row, 8.0f, island_.fill_strong);
        } else if (hovered) {
            painter.FillRounded(row, 8.0f, ScaleAlpha(island_.fill, 0.8f));
        } else if (hover_alpha > 0.01f) {
            painter.FillRounded(row, 8.0f, ScaleAlpha(island_.fill, hover_alpha));
        }

        const RectF thumb_box = ScreenshotThumbRect(row);
        painter.FillRounded(thumb_box, 7.0f, island_.fill);
        if (entry.thumbnail) {
            const RectF fitted = FitImageRect(entry.thumbnail, Inset(thumb_box, 1.0f));
            painter.PushRoundedClip(fitted, 6.0f);
            painter.DrawImage(entry.thumbnail, fitted, 1.0f, 6.0f);
            painter.PopRoundedClip();
        } else {
            DrawCaptureGlyph(painter, Inset(thumb_box, 12.0f),
                             WithAlpha(island_.text_tertiary, 0.55f));
        }

        const bool copied = copied_shot_id_ == entry.meta.id;
        // 缩略图负责用默认照片查看器打开原图，卡片其余位置直接复制；行尾固定留出反馈宽度
        const float text_right = row.right - 74.0f;
        painter.DrawText(ScreenshotClock(entry.meta.captured_ms), TextStyle::Body,
                         island_.text_primary,
                         {row.left + 104.0f, row.top + 8.0f, text_right, row.top + 32.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                         true);
        painter.DrawText(ScreenshotMetaText(entry), TextStyle::Micro, island_.text_tertiary,
                         {row.left + 104.0f, row.top + 30.0f, text_right, row.bottom - 6.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                         true);
        if (copied) {
            const RectF feedback{row.right - 68.0f, row.top + 8.0f, row.right - 12.0f,
                                 row.top + 32.0f};
            painter.DrawText(L"已复制", TextStyle::MicroStrong, island_.success, feedback,
                             DWRITE_TEXT_ALIGNMENT_TRAILING,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
    painter.PopRoundedClip();
}


}  // namespace gw
