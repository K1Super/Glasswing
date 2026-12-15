// 灵动岛数据职责：把平台快照与变更通知收敛为一次受控重绘，
// 不参与形变、输入判定与动作执行。
#include "ui/island/island_window.h"

#include "platform/file_status.h"
#include "platform/shell_icon.h"
#include "ui/core/frame_clock.h"

#include <algorithm>
#include <cmath>

namespace gw {

void IslandWindow::RequestFileIcons() {
    for (const auto& path : staging_.items()) {
        // 状态探测与图标提取都走后台线程，绘制只读缓存
        file_status_.Query(path);
        const std::wstring key = IconKey(path, L"", 48);
        if (icons_.Peek(key)) {
            continue;
        }
        if (std::find(requested_icons_.begin(), requested_icons_.end(), path) !=
            requested_icons_.end()) {
            continue;
        }
        requested_icons_.push_back(path);
        if (actions_.ensure_file_icon) {
            actions_.ensure_file_icon(path);
        }
    }
}

void IslandWindow::PollFileStatus() {
    if (!visible_ || state_ != IslandState::Expanded || tab_ != IslandTab::Files ||
        dock_hidden_ > 0.5f || staging_.items().empty()) {
        KillTimer(hwnd(), kFilePollTimer);
        return;
    }
    // 缓存 TTL 为 5 秒：每 2 秒询问一次即可让外部删除在 5 秒内反映到列表
    for (const auto& path : staging_.items()) {
        file_status_.Query(path);
    }
    SetTimer(hwnd(), kFilePollTimer, 2000, nullptr);
}

void IslandWindow::OnMediaChanged() {
    const MediaSnapshotRef previous = media_snapshot_;
    media_snapshot_ = media_.Current();
    const MediaSnapshot* before = previous.snapshot.get();
    const MediaSnapshot* now = media_snapshot_.snapshot.get();
    // 快照已经反映点击结果：乐观状态立即退场，交还给真实的播放态
    if (optimistic_active_ && now != nullptr && now->playing == optimistic_playing_) {
        optimistic_active_ = false;
    }
    const bool track_changed =
        before != nullptr && now != nullptr &&
        std::abs(before->duration_seconds - now->duration_seconds) > 0.5;
    if (track_changed) {
        // 曲目已换，旧的拖动进度与待回读位置都不再适用
        CancelSeek();
        pending_seek_seconds_ = -1.0;
        pending_seek_until_ = 0.0;
    } else if (pending_seek_seconds_ >= 0.0 && now != nullptr) {
        // 只有快照真正接近目标位置才交还真实进度，避免周期性旧快照把进度拉回
        if (std::abs(now->position_seconds - pending_seek_seconds_) <= 1.5) {
            pending_seek_seconds_ = -1.0;
            pending_seek_until_ = 0.0;
        }
    }
    UpdateTimelineTimer();
    if (state_ == IslandState::Peek && !cursor_inside_) {
        // 速览在指针离开后不应因媒体刷新而继续占据空间
        hover_leave_armed_ = true;
        SetTimer(hwnd(), kHoverLeaveTimer, island_timing::kPeekLeaveMs, nullptr);
    }
    // 播放态会改变徽记目标形态，必须推进帧循环才能看到振翅过渡
    StartFrames();
    Refresh();
}

void IslandWindow::OnClipboardChanged() {
    CancelPress();
    if (state_ == IslandState::Expanded && tab_ == IslandTab::Clipboard) {
        clipboard_.RequestThumbnails();
    }
    ClampScrolls();
    if (copied_id_ != 0) {
        const auto& entries = clipboard_.entries();
        const bool exists =
            std::any_of(entries.begin(), entries.end(), [&](const ClipEntry& entry) {
                return entry.id == copied_id_;
            });
        if (!exists) {
            copied_id_ = 0;
        }
    }
    if (tab_ == IslandTab::Clipboard &&
        hover_row_ >= static_cast<int>(clipboard_.entries().size())) {
        hover_row_ = -1;
        hover_id_ = -1;
        hover_.Set(-1);
    }
    Refresh();
}

void IslandWindow::OnScreenshotsChanged() {
    // 只有条目集合发生结构变化（新增、去重置顶、删除、清空）才会改变行索引，
    // 此时必须撤销仍指向旧行的按下目标；缩略图与预览完成不应打断点击或拖动
    const std::uint64_t structure = screenshots_.structureRevision();
    if (structure != shot_structure_revision_) {
        shot_structure_revision_ = structure;
        CancelPress();
    }
    const auto results = screenshots_.TakeCopyResults();
    if (!results.empty()) {
        const double now = AnimationClockSeconds();
        for (const auto& result : results) {
            if (result.ok) {
                copied_shot_id_ = result.id;
                copied_shot_until_ = now + island_timing::kCopiedFeedbackSeconds;
            } else {
                if (copied_shot_id_ == result.id) {
                    copied_shot_id_ = 0;
                    copied_shot_until_ = 0.0;
                }
                ShowToast(L"复制失败", false);
            }
        }
    }
    if (shot_open_id_ != 0) {
        const ScreenshotEntry* entry = ScreenshotNow(shot_open_id_);
        if (entry == nullptr) {
            // 条目已被删除或清空：预览必须立即退场，不能继续显示悬空引用
            CloseScreenshotPreview();
        } else {
            screenshots_.RequestPreview(shot_open_id_);
            if (entry->preview && shot_preview_identity_ != entry->preview->id) {
                if (shot_preview_identity_ != 0) {
                    ForgetImage(shot_preview_identity_);
                }
                shot_preview_identity_ = entry->preview->id;
            }
        }
    }
    if (state_ == IslandState::Expanded && tab_ == IslandTab::Screenshots) {
        screenshots_.RequestThumbnails();
    }
    ClampScrolls();
    if (tab_ == IslandTab::Screenshots &&
        hover_row_ >= static_cast<int>(screenshots_.entries().size())) {
        hover_row_ = -1;
        hover_id_ = -1;
        hover_.Set(-1);
    }
    ArmFeedbackTimer();
    Refresh();
}

void IslandWindow::OnStagingChanged() {
    CancelPress();
    ClampScrolls();
    // 状态探测只在暂存页可见时进行，进入页面后由周期定时器按 TTL 刷新
    PollFileStatus();
    if (!selected_file_.empty() &&
        std::find(staging_.items().begin(), staging_.items().end(), selected_file_) ==
            staging_.items().end()) {
        selected_file_.clear();
    }
    if (tab_ == IslandTab::Files &&
        hover_row_ >= static_cast<int>(staging_.items().size())) {
        hover_row_ = -1;
        hover_id_ = -1;
        hover_.Set(-1);
    }
    if (state_ == IslandState::Expanded && tab_ == IslandTab::Files) {
        RequestFileIcons();
    }
    Refresh();
}

void IslandWindow::OnImagesReady() {
    requested_icons_.clear();
    // 图标任务完成（含失败）后允许在暂存页重新请求；应用层按 30 秒节流，不会形成风暴
    if (state_ == IslandState::Expanded && tab_ == IslandTab::Files) {
        RequestFileIcons();
    }
    Refresh();
}

void IslandWindow::OnFileStatusChanged() {
    // 每次探测完成都只做一次重绘；隐藏时不产生任何渲染开销
    if (visible_) {
        Refresh();
    }
}

void IslandWindow::SetAppearance(ThemeKind kind, Tone system_tone,
                                 const SceneSample& capsule_scene,
                                 const SceneSample& panel_scene, bool animate) {
    kind_ = kind;
    system_tone_ = system_tone;
    capsule_scene_ = capsule_scene;
    panel_scene_ = panel_scene;
    ApplyRoleTokens(animate);
}

void IslandWindow::SetSceneSample(const SceneSample& capsule_scene,
                                  const SceneSample& panel_scene) {
    capsule_scene_ = capsule_scene;
    panel_scene_ = panel_scene;
    ApplyRoleTokens(true);
}

void IslandWindow::ApplyRoleTokens(bool animate) {
    const bool panel = state_ == IslandState::Expanded;
    const SurfaceRole role = panel ? SurfaceRole::IslandPanel : SurfaceRole::IslandCapsule;
    const SceneSample& sample = panel ? panel_scene_ : capsule_scene_;
    const ThemeTokens tokens =
        ResolveTheme(kind_, system_tone_, role, sample, preferred_tone_);
    preferred_tone_ = tokens.tone;
    SetThemeTokens(tokens, animate);
}

void IslandWindow::OnThemeApplied(const ThemeTokens& tokens) {
    island_ = MakeIslandPaletteView(tokens);
}

}  // namespace gw
