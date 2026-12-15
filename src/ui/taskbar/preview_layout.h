#pragma once

#include "ui/core/geometry.h"

#include <windows.h>

#include <string>
#include <vector>

namespace gw {

struct PreviewCardLayout {
    // 一个窗口一张卡片：标题行在上，缩略图占满卡片其余面积
    RectF card{};
    RectF icon{};
    RectF title{};
    RectF close{};
    RectF well{};
    int window_index{0};
};

struct PreviewLayout {
    float width_dip{0.0f};
    float height_dip{0.0f};
    std::vector<PreviewCardLayout> cards;
    int visible_count{0};
    int scroll_offset{0};
    int scroll_max{0};
    bool scrollable{false};
};

// 可见卡片数由工作区宽度决定：面板左右各留固定边距，卡片规格不变。
int PreviewVisibleCards(float work_width_dip);

// 布局只做几何，不读取任何窗口状态；scroll_offset 为已滚过的卡片数。
PreviewLayout ComputePreviewLayout(int window_count, int scroll_offset, float work_width_dip);

// 源画面在缩略图区内的适配：保持宽高比、居中，四周留 1dip 防止压住发丝边。
// 宽高比非法时退回整区，由调用方决定是否显示占位。
RectF FitPreviewThumb(const RectF& well, float source_aspect);

// 命中返回窗口下标；关闭区优先于卡片体。
int HitPreviewCard(const PreviewLayout& layout, float x, float y);
int HitPreviewClose(const PreviewLayout& layout, float x, float y);

struct PreviewWindowEntry {
    HWND hwnd{nullptr};
    std::wstring title;
};

// 卡片身份以窗口句柄为准：保留既有顺序与标题，移除已消失项，新窗口追加在末尾。
// 目录按枚举顺序重建且会随激活变化，绝不能把条目顺序当成卡片顺序。
void ReconcilePreviewWindows(std::vector<PreviewWindowEntry>& order,
                             const std::vector<PreviewWindowEntry>& incoming);

// 面板与缩略图宿主共用的唯一 DIP→像素换算入口，避免两套取整产生 1px 漂移。
RECT PreviewRectToPixels(const RectF& rect, int origin_x, int origin_y, unsigned dpi);

}  // namespace gw
