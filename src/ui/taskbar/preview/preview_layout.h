#pragma once

#include "ui/core/geometry/geometry.h"

#include <windows.h>

#include <string>
#include <vector>

namespace gw {

struct PreviewCardLayout {
    // 一个窗口一张卡片：标题行在上，缩略图按源比例自适应并占满卡片画面区
    RectF card{};
    RectF icon{};
    RectF title{};
    RectF well{};
    int window_index{0};
};

struct PreviewLayout {
    float width_dip{0.0f};
    float height_dip{0.0f};
    // 面板右上角的统一关闭按钮：只在指针位于预览面板内时显示
    RectF close{};
    std::vector<PreviewCardLayout> cards;
    int visible_count{0};
    int scroll_offset{0};
    int scroll_max{0};
    bool scrollable{false};
};

// 可见卡片数由工作区宽度决定：面板左右各留固定边距，卡片规格不变。
int PreviewVisibleCards(float work_width_dip);

// 源画面在最大画面框内的完整显示尺寸：保持比例、不裁剪，最多 192×112。
SIZE PreviewThumbSize(const SIZE& source);

// 最小化窗口的窗口矩形是任务栏图标占位（约 160×28），不能作为预览画面比例。
bool IsIconicPlaceholderSize(const SIZE& size);

// 逐窗口按真实源尺寸生成自适应卡片：缩略图完整显示且正好填满卡片画面区。
PreviewLayout ComputePreviewLayout(const std::vector<SIZE>& sources, int scroll_offset,
                                   float work_width_dip);
// 未测量时的默认布局（16:9），供启动阶段与测试使用。
PreviewLayout ComputePreviewLayout(int window_count, int scroll_offset, float work_width_dip);

// 命中返回窗口下标；面板关闭区优先于卡片体。
int HitPreviewCard(const PreviewLayout& layout, float x, float y);
bool HitPreviewClose(const PreviewLayout& layout, float x, float y);

struct PreviewWindowEntry {
    HWND hwnd{nullptr};
    std::wstring title;
};

// 卡片身份以窗口句柄为准：保留既有顺序与标题，移除已消失项，新窗口追加在末尾。
void ReconcilePreviewWindows(std::vector<PreviewWindowEntry>& order,
                             const std::vector<PreviewWindowEntry>& incoming);

// 两个窗口集合是否完全一致（与顺序无关）：用于判断是否需要重新测量画面尺寸。
bool PreviewWindowSetEquals(const std::vector<PreviewWindowEntry>& left,
                            const std::vector<PreviewWindowEntry>& right);

// 面板与缩略图宿主共用的唯一 DIP→像素换算入口。
RECT PreviewRectToPixels(const RectF& rect, int origin_x, int origin_y, unsigned dpi);

// 预览标题轮播缓存的唯一键：窗口下标、标题文本或测量 DPI 任一变化都必须
// 重测宽度并从起点重新计时；缓存下标为 -1 表示尚未测量。
bool PreviewMarqueeNeedsMeasure(int cached_window,
                                const std::wstring& cached_title,
                                unsigned cached_dpi,
                                int window_index,
                                const std::wstring& title,
                                unsigned dpi);

}  // namespace gw
