#pragma once

#include "ui/core/geometry/geometry.h"
#include "ui/taskbar/model/dock_model.h"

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
    // 溢出滚动：viewport 是图标列的可视区，scroll_max 为可滚动的总距离，
    // scroll_offset 为本次布局实际采用的位移（调用方据此回写自己的滚动状态）。
    RectF viewport{};
    float scroll_max{0.0f};
    float scroll_offset{0.0f};
};

// max_width_dip <= 0 表示不限制；超出可用宽度时先压缩格间距，再压缩格位与图标。
// 连最小可读格位都放不下时不再继续压窄（否则图标不可点击），改为固定最小格位
// 并给出横向滚动量：布局宽度始终不超过上限，任何项数都能完整访问。
DockLayout ComputeDockLayout(const DockModel& model, float max_width_dip = 0.0f,
                             float scroll_offset = 0.0f);
// 插入指示线：index 为固定项之间的 0..pinned_count 位置。
float PinnedInsertionX(const DockLayout& layout, int index);
int PinnedInsertionIndex(const DockLayout& layout, float x);
int HitDockCell(const DockLayout& layout, float x, float y);
bool HitDockBrand(const DockLayout& layout, float x, float y);

}  // namespace gw
