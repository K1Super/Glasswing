#pragma once

#include "ui/island/island_layout.h"

#include <string>

namespace gw {

class IslandWindow;
class Painter;

// 内容绘制协作者：剪贴板、截图、文件与媒体列表绘制。
class IslandContentRenderer {
public:
    explicit IslandContentRenderer(IslandWindow& owner) : owner_(owner) {}

    void DrawClipboard(Painter& painter, const IslandLayout& layout);
    void DrawScreenshots(Painter& painter, const IslandLayout& layout);
    void DrawFiles(Painter& painter, const IslandLayout& layout);
    void DrawFileIcon(Painter& painter, const std::wstring& path, const RectF& rect,
                      float opacity);
    void DrawMedia(Painter& painter, const IslandLayout& layout);
    void DrawArtworkNote(Painter& painter, const RectF& rect, float alpha);

private:
    IslandWindow& owner_;
};

}  // namespace gw
