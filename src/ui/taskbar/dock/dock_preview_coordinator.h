#pragma once

#include "ui/taskbar/dock/dock_collaborator.h"

#include <windows.h>

namespace gw {

struct DockApp;
struct DockCell;

// 预览协作者：悬停内容判定、预览会话编排与回调转发。
class DockPreviewCoordinator : public DockCollaborator {
public:
    DockPreviewCoordinator(DockDomains& domains, DockViewPort& view, DockServices& services, DockPeers& peers)
        : DockCollaborator(domains, view, services, peers) {}

    const DockCell* CellForModel(int model_index) const;
    POINT PreviewAnchor(int model_index) const;
    void ShowHoverContent();
    void DismissPreview(bool immediate);
    void NotifyPreviewHover(const DockApp* app);
    void NotifyPreviewModel();
    void ReanchorPreview();
    void OnPreviewHidden();
    void OnPreviewActivate(HWND window);
    void OnPreviewClose(HWND window);
    void OnPreviewContext(const DockApp& app, POINT point);

};

}  // namespace gw
