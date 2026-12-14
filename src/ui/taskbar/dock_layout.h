#pragma once

#include "ui/core/geometry.h"
#include "ui/taskbar/dock_model.h"

#include <vector>

namespace gw {

struct DockCell {
    RectF cell{};
    RectF icon{};
    int model_index{0};
    bool pinned{false};
};

struct DockLayout {
    float width_dip{0.0f};
    float height_dip{0.0f};
    RectF brand{};
    RectF hint{};
    std::vector<DockCell> cells;
    int pinned_cells{0};
};

// max_width_dip <= 0 表示不限制；超出可用宽度时先压缩格间距，再压缩格位与图标，
// 保证固定项过多时所有图标仍位于窗口内且可点击。
DockLayout ComputeDockLayout(const DockModel& model, float max_width_dip = 0.0f);
// 插入指示线：index 为固定项之间的 0..pinned_count 位置。
float PinnedInsertionX(const DockLayout& layout, int index);
int PinnedInsertionIndex(const DockLayout& layout, float x);
int HitDockCell(const DockLayout& layout, float x, float y);
bool HitDockBrand(const DockLayout& layout, float x, float y);

}  // namespace gw
