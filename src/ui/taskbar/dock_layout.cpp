#include "ui/taskbar/dock_layout.h"

#include "ui/core/theme.h"

#include <algorithm>

namespace gw {
namespace {

constexpr float kEmptyHintWidth = 268.0f;

}  // namespace

DockLayout ComputeDockLayout(const DockModel& model, float max_width_dip) {
    DockLayout layout;
    const float pad_x = metric::kDockPadX;
    const float content_height = metric::kDockHeight;
    const float center_y = metric::kWindowPad + content_height * 0.5f;

    layout.brand = {metric::kWindowPad + pad_x, center_y - metric::kBrandCell * 0.5f,
                    metric::kWindowPad + pad_x + metric::kBrandCell,
                    center_y + metric::kBrandCell * 0.5f};

    if (model.empty()) {
        const float hint_left = layout.brand.right + 14.0f;
        layout.hint = {hint_left, center_y - 18.0f, hint_left + kEmptyHintWidth,
                       center_y + 18.0f};
        layout.width_dip = metric::kWindowPad * 2 + pad_x * 2 + metric::kBrandCell + 14.0f +
                           kEmptyHintWidth;
        layout.height_dip = metric::kWindowPad * 2 + content_height;
        return layout;
    }

    const size_t count = model.apps.size();
    // G1 任务栏没有分组分隔线：品牌格与图标格之间只保留 8dip 间距。
    const float leading = layout.brand.right + 8.0f;
    const float tail = pad_x + metric::kWindowPad;
    // 图标最小可读尺寸：极多固定项时按比例缩小，但不小于该值
    constexpr float kMinIcon = 18.0f;
    constexpr float kMinCell = kMinIcon + 2.0f;
    float cell_size = metric::kAppCell;
    float gap = metric::kCellGap;
    if (max_width_dip > 0.0f) {
        const float available = std::max(0.0f, max_width_dip - leading - tail);
        const float natural = static_cast<float>(count) * cell_size +
                              static_cast<float>(count > 1 ? count - 1 : 0) * gap;
        if (natural > available) {
            const float no_gap = static_cast<float>(count) * cell_size;
            if (available >= no_gap && count > 1) {
                // 仅压缩格间距即可容纳
                gap = std::clamp((available - no_gap) / static_cast<float>(count - 1), 0.0f,
                                 metric::kCellGap);
            } else {
                // 间距归零后按可用宽度压缩格位，图标随之等比缩小但仍可读
                gap = 0.0f;
                cell_size = std::clamp(available / static_cast<float>(count), kMinCell,
                                       metric::kAppCell);
            }
        }
    }

    // G1 图标在 40 格内保持 28，四周留 6dip 视觉边距。
    const float icon_size =
        std::clamp(cell_size - 12.0f, kMinIcon, metric::kAppIcon);
    float x = layout.brand.right + 8.0f;

    int pinned_seen = 0;
    for (size_t i = 0; i < model.apps.size(); ++i) {
        const DockApp& app = model.apps[i];
        if (app.pinned && pinned_seen < model.pinned_count) {
            ++pinned_seen;
        }
        const float left = x;
        DockCell cell;
        cell.cell = {left, center_y - cell_size * 0.5f, left + cell_size,
                     center_y + cell_size * 0.5f};
        cell.icon = {left + (cell_size - icon_size) * 0.5f,
                     center_y - icon_size * 0.5f,
                     left + (cell_size + icon_size) * 0.5f,
                     center_y + icon_size * 0.5f};
        cell.model_index = static_cast<int>(i);
        cell.pinned = app.pinned;
        layout.cells.push_back(cell);
        x += cell_size;
        if (i + 1 < model.apps.size()) {
            x += gap;
        }
    }
    layout.pinned_cells = model.pinned_count;
    x += pad_x;
    layout.width_dip = metric::kWindowPad + x;
    layout.height_dip = metric::kWindowPad * 2 + content_height;
    return layout;
}

float PinnedInsertionX(const DockLayout& layout, int index) {
    if (layout.pinned_cells <= 0) {
        if (!layout.cells.empty()) {
            return layout.cells.front().cell.left - metric::kCellGap * 0.5f;
        }
        return layout.brand.right + 8.0f;
    }
    const int clamped = std::clamp(index, 0, layout.pinned_cells);
    if (clamped < layout.pinned_cells &&
        clamped < static_cast<int>(layout.cells.size())) {
        return layout.cells[static_cast<size_t>(clamped)].cell.left - metric::kCellGap * 0.5f;
    }
    const int last = std::min(layout.pinned_cells, static_cast<int>(layout.cells.size())) - 1;
    if (last < 0) {
        return layout.brand.right + 8.0f;
    }
    return layout.cells[static_cast<size_t>(last)].cell.right + metric::kCellGap * 0.5f;
}

int PinnedInsertionIndex(const DockLayout& layout, float x) {
    if (layout.pinned_cells <= 0) {
        return 0;
    }
    int index = 0;
    for (int i = 0; i < layout.pinned_cells && i < static_cast<int>(layout.cells.size()); ++i) {
        const RectF& cell = layout.cells[static_cast<size_t>(i)].cell;
        if (x < (cell.left + cell.right) * 0.5f) {
            break;
        }
        ++index;
    }
    return index;
}

int HitDockCell(const DockLayout& layout, float x, float y) {
    for (const auto& cell : layout.cells) {
        if (x >= cell.cell.left && x <= cell.cell.right && y >= cell.cell.top &&
            y <= cell.cell.bottom) {
            return cell.model_index;
        }
    }
    return -1;
}

bool HitDockBrand(const DockLayout& layout, float x, float y) {
    return x >= layout.brand.left && x <= layout.brand.right && y >= layout.brand.top &&
           y <= layout.brand.bottom;
}

}  // namespace gw
