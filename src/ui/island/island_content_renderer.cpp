// 灵动岛列表与媒体页绘制职责：剪贴板、截图与暂存页的列表/网格、空态与拖放提示。
#include "ui/island/island_content_renderer.h"
#include "ui/island/island_window.h"

#include "platform/media/media_source.h"
#include "platform/media/media_timeline.h"
#include "platform/storage/file_status.h"
#include "platform/shell/shell_icon.h"
#include "base/i18n/strings.h"
#include "ui/core/render/painter.h"
#include "ui/island/island_clipboard_text.h"
#include "ui/island/island_draw_util.h"

#include <algorithm>

namespace gw {
using namespace island_draw;

namespace {

using namespace island_draw;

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
    return entry.meta.source == ScreenshotSource::Folder
               ? i18n::Text(i18n::StringId::ScreenshotSourceFolder)
               : i18n::Text(i18n::StringId::ScreenshotSourceSystem);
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

}

void IslandContentRenderer::DrawClipboard(Painter& painter, const IslandLayout& layout) {
    const auto& entries = services_.clipboard.entries();
    const RectF header{layout.list.left, layout.list.top - 26.0f, layout.list.right,
                       layout.list.top - 4.0f};
    painter.DrawText(i18n::Text(i18n::StringId::ClipboardRecentHeader), TextStyle::Caption,
                     domains_.appearance.island_.text_tertiary, header,
                     DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    if (entries.empty()) {
        const float cx = (layout.list.left + layout.list.right) * 0.5f;
        const float cy = (layout.list.top + layout.list.bottom) * 0.5f;
        const RectF outline{cx - 12.0f, cy - 44.0f, cx + 12.0f, cy - 16.0f};
        painter.DrawRoundedHairline(outline, 3.0f, WithAlpha(domains_.appearance.island_.text_tertiary, 0.6f));
        painter.FillRounded({cx - 5.0f, cy - 48.0f, cx + 5.0f, cy - 42.0f}, 1.5f,
                            WithAlpha(domains_.appearance.island_.text_tertiary, 0.6f));
        painter.DrawText(i18n::Text(i18n::StringId::ClipboardEmptyTitle), TextStyle::Body, domains_.appearance.island_.text_secondary,
                         {layout.list.left, cy - 2.0f, layout.list.right, cy + 22.0f},
                         DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        painter.DrawText(i18n::Text(i18n::StringId::ClipboardEmptyHint), TextStyle::Micro, domains_.appearance.island_.text_tertiary,
                         {layout.list.left, cy + 22.0f, layout.list.right, cy + 40.0f},
                         DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    painter.PushRoundedClip(layout.list, 10.0f);
    const float scroll = domains_.content.scroll_[static_cast<int>(IslandTab::Clipboard)];
    const float step = layout.row_height + layout.row_gap;
    const int first = std::max(0, static_cast<int>(scroll / step) - 1);
    const int last = std::min(static_cast<int>(entries.size()),
                              first + layout.visible_rows + 2);
    for (int index = first; index < last; ++index) {
        const ClipEntry& entry = entries[static_cast<size_t>(index)];
        const RectF row = ListRowRect(layout, index, scroll);
        if (row.bottom < layout.list.top || row.top > layout.list.bottom) {
            continue;
        }
        const bool hovered = domains_.gesture.hover_row_ == index;
        const bool pressed =
            peers_.input->IsPressed(IslandHit{IslandHit::Kind::ClipboardRow, index, true});
        const float hover_alpha = domains_.gesture.hover_.Alpha(100 + index);
        if (pressed) {
            painter.FillGlassChip(row, 8.0f, domains_.appearance.island_.fill_strong, domains_.appearance.island_.chip);
        } else if (hovered) {
            painter.FillGlassChip(row, 8.0f, domains_.appearance.island_.fill, domains_.appearance.island_.chip, 0.8f);
        } else if (hover_alpha > 0.01f) {
            painter.FillGlassChip(row, 8.0f, domains_.appearance.island_.fill, domains_.appearance.island_.chip,
                                  hover_alpha);
        }

        const bool image_row = entry.kind == ClipKind::Image && entry.thumbnail;
        // 列表行不再绘制类型图标；只有真实图片条目保留缩略图作为内容预览
        float text_left = row.left + 14.0f;
        if (image_row) {
            const RectF thumb{row.left + 8.0f, row.top + 8.0f, row.left + 64.0f,
                              row.bottom - 8.0f};
            painter.FillRounded(thumb, 8.0f, domains_.appearance.island_.fill);
            painter.DrawImage(entry.thumbnail, thumb, 1.0f, 8.0f);
            text_left = row.left + 72.0f;
        }

        std::wstring meta;
        switch (entry.kind) {
            case ClipKind::Text:
                meta = i18n::Text(i18n::StringId::ClipKindText);
                break;
            case ClipKind::Image:
                meta = i18n::Text(i18n::StringId::ClipKindImage);
                break;
            case ClipKind::Files:
                meta = entry.files.size() > 1
                           ? i18n::FormatCount(i18n::StringId::ClipMetaFileCount,
                                               entry.files.size())
                           : i18n::Text(i18n::StringId::ClipKindFiles);
                break;
        }
        // 时间并入副行，整张卡片都是复制目标，文字铺满行宽
        meta += L" · " + FormatClock(entry.timestamp_ms);

        const bool copied = entry.id == domains_.feedback.copied_id_;
        // 行尾固定留出反馈宽度：复制态不改变正文宽度，文字不会横向跳动
        const float text_right = row.right - 74.0f;
        painter.DrawText(island_draw::ClipboardRowPrimaryText(entry), TextStyle::Body, domains_.appearance.island_.text_primary,
                         {text_left, row.top + 6.0f, text_right, row.top + 30.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                         true);
        painter.DrawText(meta, TextStyle::Micro, domains_.appearance.island_.text_tertiary,
                         {text_left, row.top + 30.0f, text_right, row.bottom - 6.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        if (copied) {
            const RectF feedback{row.right - 68.0f, row.top + 8.0f, row.right - 12.0f,
                                 row.top + 32.0f};
            painter.DrawText(i18n::Text(i18n::StringId::Copied), TextStyle::MicroStrong, domains_.appearance.island_.success, feedback,
                             DWRITE_TEXT_ALIGNMENT_TRAILING,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
    painter.PopRoundedClip();
}

void IslandContentRenderer::DrawFileIcon(Painter& painter,
                                const std::wstring& path,
                                const RectF& rect,
                                float opacity) {
    const ImageRef icon = services_.icons.Peek(IconKey(path, L"", peers_.geometry->FileIconPixelSize()));
    if (icon) {
        painter.DrawImage(icon, rect, opacity, 0.0f);
        return;
    }
    // 绘制只读后台缓存：文件系统查询绝不在界面线程执行。
    // 占位图形按框尺寸等比缩放，缩放显示器与大图标格子里都不会变成小图形
    const bool folder = services_.file_status.Peek(path) == FileStatusCache::State::Folder;
    const D2D1_COLOR_F color = WithAlpha(domains_.appearance.island_.text_tertiary, 0.9f * opacity);
    const float scale = std::min(rect.width(), rect.height()) / 26.0f;
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    if (folder) {
        painter.FillRounded({cx - 9.0f * scale, cy - 8.0f * scale, cx - 1.0f * scale,
                             cy - 3.0f * scale}, 1.0f * scale, color);
        painter.FillRounded({cx - 9.0f * scale, cy - 5.0f * scale, cx + 9.0f * scale,
                             cy + 8.0f * scale}, 2.0f * scale, color);
        return;
    }
    const RectF page{rect.left + 7.0f * scale, rect.top + 4.0f * scale,
                     rect.right - 7.0f * scale, rect.bottom - 4.0f * scale};
    painter.DrawRoundedHairline(page, 2.0f * scale, color, std::max(1.0f, scale));
    painter.DrawLine(page.left + 4.0f * scale, page.top + 8.0f * scale,
                     page.right - 4.0f * scale, page.top + 8.0f * scale, color,
                     std::max(1.0f, scale));
    painter.DrawLine(page.left + 4.0f * scale, page.top + 12.0f * scale,
                     page.right - 6.0f * scale, page.top + 12.0f * scale, color,
                     std::max(1.0f, scale));
}

void IslandContentRenderer::DrawFiles(Painter& painter, const IslandLayout& layout) {
    const auto& files = services_.staging.items();
    // 与「最近复制」同款行头：只有标题；网格左内边与标题对齐
    const RectF header{layout.list.left + 4.0f, layout.list.top - 26.0f, layout.list.right,
                       layout.list.top - 4.0f};
    if (domains_.drop.drop_active_ && domains_.drop.drop_acceptable_) {
        painter.DrawText(
            i18n::FormatCount(i18n::StringId::StagingDropHint,
                              domains_.drop.drop_paths_.size()),
            TextStyle::CaptionStrong, domains_.appearance.island_.text_primary, header,
            DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    } else {
        painter.DrawText(i18n::Text(i18n::StringId::StagingHeader), TextStyle::Caption, domains_.appearance.island_.text_tertiary, header,
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    if (files.empty()) {
        // 空态与剪贴板/截图一致：纯笔画加两行字，不铺底色与描边
        const RectF zone = layout.drop_zone;
        const bool dropping = domains_.drop.drop_active_ && domains_.drop.drop_acceptable_;
        const float cx = (zone.left + zone.right) * 0.5f;
        const float cy = (zone.top + zone.bottom) * 0.5f;
        const D2D1_COLOR_F glyph =
            WithAlpha(domains_.appearance.island_.text_secondary, dropping ? 1.0f : 0.85f);
        painter.DrawLine(cx, cy - 38.0f, cx, cy - 18.0f, glyph, 1.2f);
        painter.DrawLine(cx - 6.0f, cy - 24.0f, cx, cy - 18.0f, glyph, 1.2f);
        painter.DrawLine(cx + 6.0f, cy - 24.0f, cx, cy - 18.0f, glyph, 1.2f);
        painter.DrawLine(cx - 12.0f, cy - 14.0f, cx + 12.0f, cy - 14.0f, glyph, 1.2f);
        painter.DrawText(i18n::Text(i18n::StringId::StagingEmptyTitle), TextStyle::Body, domains_.appearance.island_.text_secondary,
                         {zone.left, cy - 2.0f, zone.right, cy + 22.0f},
                         DWRITE_TEXT_ALIGNMENT_CENTER,
                         DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        painter.DrawText(i18n::Text(i18n::StringId::StagingEmptyHint), TextStyle::Micro, domains_.appearance.island_.text_tertiary,
                         {zone.left, cy + 22.0f, zone.right, cy + 40.0f},
                         DWRITE_TEXT_ALIGNMENT_CENTER,
                         DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    painter.PushRoundedClip(layout.list, 10.0f);
    const float scroll = domains_.content.scroll_[static_cast<int>(IslandTab::Files)];
    const float step = layout.row_height + layout.row_gap;
    const int rows = GridRowCount(static_cast<int>(files.size()), layout.columns);
    const int first_row = std::max(0, static_cast<int>(scroll / step) - 1);
    const int last_row = std::min(rows, first_row + layout.visible_rows + 2);
    for (int row = first_row; row < last_row; ++row) {
        for (int column = 0; column < layout.columns; ++column) {
            const int index = row * layout.columns + column;
            if (index >= static_cast<int>(files.size())) {
                break;
            }
            const std::wstring& path = files[static_cast<size_t>(index)];
            const RectF cell = GridCellRect(layout, index, scroll);
            if (cell.bottom < layout.list.top || cell.top > layout.list.bottom) {
                continue;
            }
            const bool hovered = domains_.gesture.hover_row_ == index;
            const bool cell_pressed = peers_.input->IsPressed(IslandHit{IslandHit::Kind::FileCell, index, true});
            // 背景块固定包住图标与单行文件名：宽度吃掉格子内边，文件名可读性优先；
            // 悬停与按下共用同一种颜色，悬停即时生效，不做淡出；单击不保留选中态
            const RectF block{cell.left + 4.0f, cell.top + 2.0f, cell.right - 4.0f,
                              cell.top + 76.0f};
            if (hovered || cell_pressed) {
                painter.FillGlassChip(block, 8.0f, domains_.appearance.island_.fill_strong,
                                      domains_.appearance.island_.chip);
            }

            const FileStatusCache::State state = services_.file_status.Peek(path);
            const bool missing = state == FileStatusCache::State::Missing;
            const float icon_left = cell.left + (cell.width() - 48.0f) * 0.5f;
            const RectF icon_rect{icon_left, cell.top + 4.0f, icon_left + 48.0f,
                                  cell.top + 52.0f};
            // 按下反馈落在图标明度上：不改背景、不改几何、不引入第二种颜色
            peers_.content_renderer->DrawFileIcon(painter, path, icon_rect,
                         cell_pressed ? 0.90f : (missing ? 0.30f : 1.0f));

            // 文件名显示完整名称与后缀（去掉目录路径）。
            // 单行省略 + 轴向裁剪兜底，文字宽由块决定，绝不溢出背景
            const D2D1_COLOR_F name_color =
                missing ? domains_.appearance.island_.danger
                        : (hovered ? domains_.appearance.island_.text_primary : domains_.appearance.island_.text_secondary);
            // 字重恒定：悬停只改颜色，不改变字体
            const TextStyle name_style = TextStyle::Caption;
            const RectF label{block.left + 4.0f, cell.top + 56.0f, block.right - 4.0f,
                              cell.top + 72.0f};
            painter.PushAxisClip(label);
            painter.DrawText(FileDisplayName(path), name_style, name_color, label,
                             DWRITE_TEXT_ALIGNMENT_CENTER,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            painter.PopAxisClip();
        }
    }
    painter.PopRoundedClip();
}

void IslandContentRenderer::DrawScreenshots(Painter& painter, const IslandLayout& layout) {
    const auto& entries = services_.screenshots.entries();
    const RectF header{layout.list.left, layout.list.top - 26.0f, layout.list.right,
                       layout.list.top - 4.0f};
    painter.DrawText(i18n::Text(i18n::StringId::ScreenshotRecentHeader), TextStyle::Caption, domains_.appearance.island_.text_tertiary, header,
                     DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    if (entries.empty()) {
        const float cx = (layout.list.left + layout.list.right) * 0.5f;
        const float cy = (layout.list.top + layout.list.bottom) * 0.5f;
        DrawCaptureGlyph(painter, {cx - 26.0f, cy - 46.0f, cx + 26.0f, cy - 20.0f},
                         WithAlpha(domains_.appearance.island_.text_tertiary, 0.6f));
        painter.DrawText(i18n::Text(i18n::StringId::ScreenshotEmptyTitle), TextStyle::Body, domains_.appearance.island_.text_secondary,
                         {layout.list.left, cy - 2.0f, layout.list.right, cy + 22.0f},
                         DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        painter.DrawText(i18n::Text(i18n::StringId::ScreenshotEmptyHint), TextStyle::Micro,
                         domains_.appearance.island_.text_tertiary,
                         {layout.list.left, cy + 22.0f, layout.list.right, cy + 40.0f},
                         DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }

    painter.PushRoundedClip(layout.list, 10.0f);
    const float scroll = domains_.content.scroll_[static_cast<int>(IslandTab::Screenshots)];
    const float step = layout.row_height + layout.row_gap;
    const int first = std::max(0, static_cast<int>(scroll / step) - 1);
    const int last = std::min(static_cast<int>(entries.size()),
                              first + layout.visible_rows + 2);
    for (int index = first; index < last; ++index) {
        const ScreenshotEntry& entry = entries[static_cast<size_t>(index)];
        const RectF row = ListRowRect(layout, index, scroll);
        if (row.bottom < layout.list.top || row.top > layout.list.bottom) {
            continue;
        }
        const bool hovered = domains_.gesture.hover_row_ == index;
        const bool row_pressed =
            peers_.input->IsPressed(IslandHit{IslandHit::Kind::ScreenshotRow, index, true});
        const bool image_pressed =
            peers_.input->IsPressed(IslandHit{IslandHit::Kind::ScreenshotImage, index, true});
        const float hover_alpha = domains_.gesture.hover_.Alpha(800 + index);
        if (row_pressed || image_pressed) {
            painter.FillGlassChip(row, 8.0f, domains_.appearance.island_.fill_strong, domains_.appearance.island_.chip);
        } else if (hovered) {
            painter.FillGlassChip(row, 8.0f, domains_.appearance.island_.fill, domains_.appearance.island_.chip, 0.8f);
        } else if (hover_alpha > 0.01f) {
            painter.FillGlassChip(row, 8.0f, domains_.appearance.island_.fill, domains_.appearance.island_.chip,
                                  hover_alpha);
        }

        const RectF thumb_box = ScreenshotThumbRect(row);
        painter.FillRounded(thumb_box, 7.0f, domains_.appearance.island_.fill);
        if (entry.thumbnail) {
            const RectF fitted = FitImageRect(entry.thumbnail, Inset(thumb_box, 1.0f));
            painter.PushRoundedClip(fitted, 6.0f);
            painter.DrawImage(entry.thumbnail, fitted, 1.0f, 6.0f);
            painter.PopRoundedClip();
        } else {
            DrawCaptureGlyph(painter, Inset(thumb_box, 12.0f),
                             WithAlpha(domains_.appearance.island_.text_tertiary, 0.55f));
        }

        const bool copied = domains_.feedback.copied_shot_id_ == entry.meta.id;
        // 缩略图负责用默认照片查看器打开原图，卡片其余位置直接复制；行尾固定留出反馈宽度
        const float text_right = row.right - 74.0f;
        painter.DrawText(ScreenshotClock(entry.meta.captured_ms), TextStyle::Body,
                         domains_.appearance.island_.text_primary,
                         {row.left + 104.0f, row.top + 8.0f, text_right, row.top + 32.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                         true);
        painter.DrawText(ScreenshotMetaText(entry), TextStyle::Micro, domains_.appearance.island_.text_tertiary,
                         {row.left + 104.0f, row.top + 30.0f, text_right, row.bottom - 6.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                         true);
        if (copied) {
            const RectF feedback{row.right - 68.0f, row.top + 8.0f, row.right - 12.0f,
                                 row.top + 32.0f};
            painter.DrawText(i18n::Text(i18n::StringId::Copied), TextStyle::MicroStrong, domains_.appearance.island_.success, feedback,
                             DWRITE_TEXT_ALIGNMENT_TRAILING,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
    painter.PopRoundedClip();
}

void IslandContentRenderer::DrawArtworkNote(Painter& painter, const RectF& rect, float alpha) {
    // 缺封面占位：双联音符纯笔画，不使用品牌几何，也不引入位图资源
    const float side = std::min(rect.width(), rect.height());
    if (side <= 8.0f || alpha <= 0.004f) {
        return;
    }
    const float note = side * 0.42f;
    const float left = (rect.left + rect.right) * 0.5f - note * 0.5f;
    const float top = (rect.top + rect.bottom) * 0.5f - note * 0.5f;
    const D2D1_COLOR_F ink = WithAlpha(domains_.appearance.island_.text_tertiary, 0.55f * alpha);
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

void IslandContentRenderer::DrawMedia(Painter& painter, const IslandLayout& layout) {
    const float presence = domains_.media.presence_;
    // 面板空态与媒体内容按同一在场相位顺序交接：旧内容先退场，媒体内容后入场
    const float media_alpha = MediaPresenceAlpha(presence, true);
    const float ambient_alpha = AmbientPresenceAlpha(presence);
    if (ambient_alpha > 0.004f) {
        peers_.renderer->DrawEmptyMedia(painter, layout, ambient_alpha);
    }
    const MediaSnapshot* snapshot = peers_.content_controller->MediaDisplay();
    if (snapshot == nullptr || media_alpha <= 0.004f) {
        return;
    }

    const MediaSnapshot* previous = peers_.content_controller->MediaSwapPrevious();
    const float swap = domains_.media.content_swap_;
    const bool swap_active = previous != nullptr && swap < 0.999f;
    const float swap_out = MediaSwapOutAlpha(swap);
    const float swap_in = MediaSwapInAlpha(swap);
    // 标题由内容控制器按快照与语言缓存，绘制层只读，避免逐帧清洗与字符串分配
    const std::wstring& title = peers_.content_controller->DisplayTitle();
    const std::wstring& previous_title = peers_.content_controller->SwapPreviousTitle();

    const bool art_crossfade =
        swap_active && previous->artwork != nullptr && snapshot->artwork != nullptr &&
        previous->artwork->id != snapshot->artwork->id;
    if (art_crossfade) {
        painter.DrawImage(previous->artwork, layout.art, media_alpha * swap_out, 14.0f);
        painter.DrawImage(snapshot->artwork, layout.art, media_alpha * swap_in, 14.0f);
    } else if (snapshot->artwork != nullptr) {
        painter.DrawImage(snapshot->artwork, layout.art, media_alpha, 14.0f);
    } else if (swap_active && previous->artwork != nullptr) {
        // 新快照暂无封面：旧封面在交接期内淡出，避免瞬间消失
        painter.DrawImage(previous->artwork, layout.art, media_alpha * swap_out, 14.0f);
    } else {
        painter.FillRounded(layout.art, 14.0f,
                            ScaleAlpha(domains_.appearance.island_.fill, media_alpha));
        peers_.content_renderer->DrawArtworkNote(painter, layout.art, media_alpha);
    }

    // 标题与歌手换曲交叉淡化；文本相同只画一次，避免叠画中途变暗。
    // 面板内标题采用固定单行省略号裁剪：超长标题只在标题带内收束，
    // 不换行、不滚动、不改变布局，也不会遮挡任何控件。
    const bool title_changed = swap_active && previous_title != title;
    if (title_changed) {
        painter.DrawText(previous_title, TextStyle::Title2,
                         ScaleAlpha(domains_.appearance.island_.text_primary,
                                    media_alpha * swap_out),
                         layout.title, DWRITE_TEXT_ALIGNMENT_LEADING,
                         DWRITE_PARAGRAPH_ALIGNMENT_NEAR, kPanelTitleSingleLineEllipsis);
        painter.DrawText(title, TextStyle::Title2,
                         ScaleAlpha(domains_.appearance.island_.text_primary,
                                    media_alpha * swap_in),
                         layout.title, DWRITE_TEXT_ALIGNMENT_LEADING,
                         DWRITE_PARAGRAPH_ALIGNMENT_NEAR, kPanelTitleSingleLineEllipsis);
    } else {
        painter.DrawText(title, TextStyle::Title2,
                         ScaleAlpha(domains_.appearance.island_.text_primary, media_alpha),
                         layout.title, DWRITE_TEXT_ALIGNMENT_LEADING,
                         DWRITE_PARAGRAPH_ALIGNMENT_NEAR, kPanelTitleSingleLineEllipsis);
    }

    const std::wstring artist = MediaSecondaryLabel(snapshot->artist, snapshot->source_app);
    const bool artist_changed =
        swap_active &&
        MediaSecondaryLabel(previous->artist, previous->source_app) != artist;
    if (artist_changed) {
        painter.DrawText(MediaSecondaryLabel(previous->artist, previous->source_app),
                         TextStyle::Body,
                         ScaleAlpha(domains_.appearance.island_.text_secondary,
                                    media_alpha * swap_out),
                         layout.artist, DWRITE_TEXT_ALIGNMENT_LEADING,
                         DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
        painter.DrawText(artist, TextStyle::Body,
                         ScaleAlpha(domains_.appearance.island_.text_secondary,
                                    media_alpha * swap_in),
                         layout.artist, DWRITE_TEXT_ALIGNMENT_LEADING,
                         DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    } else {
        painter.DrawText(artist, TextStyle::Body,
                         ScaleAlpha(domains_.appearance.island_.text_secondary, media_alpha),
                         layout.artist, DWRITE_TEXT_ALIGNMENT_LEADING,
                         DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    }
    painter.DrawText(peers_.content_controller->DisplayPlayingVisual()
                         ? i18n::Text(i18n::StringId::MediaPlaying)
                         : i18n::Text(i18n::StringId::MediaPaused),
                     TextStyle::Caption,
                     ScaleAlpha(domains_.appearance.island_.text_tertiary, media_alpha),
                     layout.meta, DWRITE_TEXT_ALIGNMENT_LEADING,
                     DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

    const double duration = snapshot->duration_seconds;
    const double position = peers_.content_controller->DisplayPosition();
    // 时长未知（直播或元数据缺失）时不画轨道、不显示剩余时间，
    // 只保留已播放时间；seek 命中同步关闭，避免对不可跳转内容给出假承诺
    const MediaProgressSemantics progress =
        ResolveMediaProgress(duration > 0.0, snapshot->can_seek);
    const float fraction =
        progress.track_visible
            ? static_cast<float>(std::clamp(position / duration, 0.0, 1.0))
            : 0.0f;
    const bool active =
        progress.track_visible &&
        (domains_.gesture.seeking_ || domains_.gesture.hover_.Alpha(13) > 0.05f);
    // 极简进度条：固定 3dip 中性细条，填充为纯白，不使用渐变与装饰
    constexpr float kTrackThickness = 3.0f;
    const float center_y = (layout.progress_track.top + layout.progress_track.bottom) * 0.5f;
    const RectF track{layout.progress_track.left, center_y - kTrackThickness * 0.5f,
                      layout.progress_track.right, center_y + kTrackThickness * 0.5f};
    if (progress.track_visible) {
        painter.FillRounded(track, kTrackThickness * 0.5f,
                            ScaleAlpha(domains_.appearance.island_.text_primary,
                                       0.14f * media_alpha));
        if (fraction > 0.0f) {
            const float fill_right = track.left + track.width() * fraction;
            if (fill_right - track.left > 0.75f) {
                painter.FillRounded({track.left, track.top, fill_right, track.bottom},
                                    kTrackThickness * 0.5f,
                                    ScaleAlpha(domains_.appearance.island_.text_primary,
                                               0.88f * media_alpha));
            }
        }
        if (active) {
            const float thumb_x = track.left + track.width() * fraction;
            painter.FillEllipse(thumb_x, center_y, 3.5f, 3.5f,
                                ScaleAlpha(domains_.appearance.island_.text_primary,
                                           media_alpha));
        }
    }

    const float label_top = layout.progress_track.bottom + 4.0f;
    const D2D1_COLOR_F time_color =
        ScaleAlpha(active ? domains_.appearance.island_.text_secondary
                          : domains_.appearance.island_.text_tertiary,
                   media_alpha);
    if (progress.track_visible) {
        painter.DrawText(FormatDuration(position), TextStyle::Micro, time_color,
                         {layout.progress_track.left, label_top, layout.progress_track.right,
                          label_top + 16.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
    if (progress.remaining_visible) {
        painter.DrawText(L"-" + FormatDuration(std::max(0.0, duration - position)),
                         TextStyle::Micro, time_color,
                         {layout.progress_track.left, label_top, layout.progress_track.right,
                          label_top + 16.0f},
                         DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }

    const float play_center_x = (layout.play.left + layout.play.right) * 0.5f;
    const float play_center_y = (layout.play.top + layout.play.bottom) * 0.5f;
    const bool play_pressed = peers_.input->IsPressed(IslandHit{IslandHit::Kind::Play, -1, true});
    const float play_hover = domains_.gesture.hover_.Alpha(11);
    D2D1_COLOR_F play_fill = domains_.appearance.island_.fill;
    if (play_pressed) {
        play_fill = domains_.appearance.island_.fill_strong;
    } else if (play_hover > 0.05f) {
        play_fill = MixColor(domains_.appearance.island_.fill, domains_.appearance.island_.fill_strong, play_hover);
    }
    painter.FillGlassEllipse(play_center_x, play_center_y, 21.0f, 21.0f, play_fill,
                             domains_.appearance.island_.chip, media_alpha);
    // 面板内的完整控制键沿用三角/双竖线：可点击的播放控制必须语义明确
    peers_.renderer->DrawPlayGlyph(
        painter, layout.play, peers_.content_controller->DisplayPlayingVisual(),
        ScaleAlpha(snapshot->can_toggle
                       ? domains_.appearance.island_.text_primary
                       : WithAlpha(domains_.appearance.island_.text_tertiary, 0.5f),
                   media_alpha),
        1.0f);

    const bool previous_pressed =
        peers_.input->IsPressed(IslandHit{IslandHit::Kind::Previous, -1, true});
    const float previous_hover = domains_.gesture.hover_.Alpha(10);
    if (previous_pressed) {
        painter.FillGlassEllipse((layout.previous.left + layout.previous.right) * 0.5f,
                                 (layout.previous.top + layout.previous.bottom) * 0.5f, 18.0f,
                                 18.0f, domains_.appearance.island_.fill_strong,
                                 domains_.appearance.island_.chip, media_alpha);
    } else if (previous_hover > 0.02f) {
        painter.FillGlassEllipse((layout.previous.left + layout.previous.right) * 0.5f,
                                 (layout.previous.top + layout.previous.bottom) * 0.5f, 18.0f,
                                 18.0f, domains_.appearance.island_.fill,
                                 domains_.appearance.island_.chip,
                                 previous_hover * media_alpha);
    }
    peers_.renderer->DrawSkipGlyph(
        painter, layout.previous, false,
        ScaleAlpha(snapshot->can_previous
                       ? domains_.appearance.island_.text_primary
                       : WithAlpha(domains_.appearance.island_.text_tertiary, 0.4f),
                   media_alpha));

    const bool next_pressed = peers_.input->IsPressed(IslandHit{IslandHit::Kind::Next, -1, true});
    const float next_hover = domains_.gesture.hover_.Alpha(12);
    if (next_pressed) {
        painter.FillGlassEllipse((layout.next.left + layout.next.right) * 0.5f,
                                 (layout.next.top + layout.next.bottom) * 0.5f, 18.0f, 18.0f,
                                 domains_.appearance.island_.fill_strong,
                                 domains_.appearance.island_.chip, media_alpha);
    } else if (next_hover > 0.02f) {
        painter.FillGlassEllipse((layout.next.left + layout.next.right) * 0.5f,
                                 (layout.next.top + layout.next.bottom) * 0.5f, 18.0f, 18.0f,
                                 domains_.appearance.island_.fill, domains_.appearance.island_.chip,
                                 next_hover * media_alpha);
    }
    peers_.renderer->DrawSkipGlyph(
        painter, layout.next, true,
        ScaleAlpha(snapshot->can_next
                       ? domains_.appearance.island_.text_primary
                       : WithAlpha(domains_.appearance.island_.text_tertiary, 0.4f),
                   media_alpha));
}

}  // namespace gw
