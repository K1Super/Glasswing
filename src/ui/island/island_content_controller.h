#pragma once

#include "ui/island/island_collaborator.h"

#include "platform/media/media_session.h"
#include "ui/core/theme/theme.h"
#include "ui/island/island_layout.h"

#include <cstdint>
#include <string>

namespace gw {


// 内容控制协作者：列表页签、条目动作、数据变更接入、媒体展示值与状态轮询。
class IslandContentController : public IslandCollaborator {
public:
    IslandContentController(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

    void HandleTab(IslandTab tab);
    int ItemCountFor(IslandTab tab) const;
    void ClearList(IslandTab tab);
    void HandleClipboardClick(std::uint64_t id);
    void HandleScreenshotCopy(std::uint64_t id);
    void RemoveClipboardEntry(std::uint64_t id);
    void RemoveScreenshotEntry(std::uint64_t id);
    void ActivateHit(const IslandHit& hit);
    void OnMediaChanged();
    void OnClipboardChanged();
    void OnScreenshotsChanged();
    void OnStagingChanged();
    void OnImagesReady();
    void OnFileStatusChanged();
    void SetAppearance(ThemeKind kind, Tone system_tone, const SceneSample& capsule_scene,
                       const SceneSample& panel_scene, bool animate);
    void SetSceneSample(const SceneSample& capsule_scene, const SceneSample& panel_scene,
                        bool animate);
    void ApplyRoleTokens(bool animate);
    void OnThemeApplied(const ThemeTokens& tokens);
    void RefreshUnlessDragOut();
    void RequestFileIcons();
    void PollFileStatus();
    const MediaSnapshot* MediaNow() const;
    bool MediaPresent() const;
    bool DisplayPlaying() const;
    double DisplayDuration() const;
    double DisplayPosition() const;
    void SyncArtworkSpan(bool animate);
    void OnFilePollTimer();

};

}  // namespace gw
