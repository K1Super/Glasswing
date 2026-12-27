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
    // 唤醒收敛：媒体过渡落到目标态，幽灵播放态与跨睡眠 seek 回执作废
    void OnSystemResume();
    void OnClipboardChanged();
    void OnScreenshotsChanged();
    void OnStagingChanged();
    void OnImagesReady();
    void OnFileStatusChanged();
    void SetAppearance(ThemeKind kind, Tone system_tone, bool animate);
    void ApplyTokens(bool animate);
    void OnThemeApplied(const ThemeTokens& tokens);
    void RefreshUnlessDragOut();
    void RequestFileIcons();
    void PollFileStatus();
    const MediaSnapshot* MediaNow() const;
    // 绘制用展示快照：live 不可用但仍在退场时回退到最后一份在场快照
    const MediaSnapshot* MediaDisplay() const;
    // 换曲交叉淡化的旧内容；不在换曲期返回 nullptr
    const MediaSnapshot* MediaSwapPrevious() const;
    // 绘制用标题：按快照与当前语言缓存，渲染器只读不再逐帧清洗
    const std::wstring& DisplayTitle() const { return domains_.media.display_title_; }
    const std::wstring& SwapPreviousTitle() const { return domains_.media.swap_title_; }
    void OnLanguageChanged();
    bool MediaPresent() const;
    bool DisplayPlaying() const;
    // 绘制用播放态：退场淡出期沿用展示快照的最后播放态，避免图标中途翻转
    bool DisplayPlayingVisual() const;
    // 频谱指示的跳动能量与真实播放态对齐：目标变化时启动跳动与静止的交接
    void SyncPlayVisual();
    double DisplayDuration() const;
    double DisplayPosition() const;
    void SyncArtworkSpan(bool animate);
    void SyncMediaPresence(bool animate);
    void OnFilePollTimer();

private:
    void RefreshMediaTitles();
};

}  // namespace gw
