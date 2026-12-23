#pragma once

#include "ui/island/island_collaborator.h"

#include "ui/island/island_layout.h"

#include <string>

namespace gw {

class Painter;

// 内容绘制协作者：剪贴板、截图、文件与媒体列表绘制。
class IslandContentRenderer : public IslandCollaborator {
public:
    IslandContentRenderer(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

    void DrawClipboard(Painter& painter, const IslandLayout& layout);
    void DrawScreenshots(Painter& painter, const IslandLayout& layout);
    void DrawFiles(Painter& painter, const IslandLayout& layout);
    void DrawFileIcon(Painter& painter, const std::wstring& path, const RectF& rect,
                      float opacity);
    void DrawMedia(Painter& painter, const IslandLayout& layout);
    void DrawArtworkNote(Painter& painter, const RectF& rect, float alpha);

};

}  // namespace gw
