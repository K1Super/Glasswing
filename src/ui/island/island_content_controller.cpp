// 灵动岛内容控制职责：列表页签、条目动作、数据变更接入、媒体展示值与状态轮询。
#include "ui/island/island_content_controller.h"
#include "ui/island/island_window.h"

#include "platform/media/media_timeline.h"
#include "platform/storage/file_status.h"
#include "platform/shell/shell_icon.h"
#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"

#include <algorithm>
#include <cmath>

namespace gw {

const MediaSnapshot* IslandContentController::MediaNow() const {
    return owner_.media_snapshot_.snapshot.get();
}

bool IslandContentController::MediaPresent() const {
    const MediaSnapshot* snapshot = owner_.content_controller_.MediaNow();
    return snapshot != nullptr && snapshot->available;
}

bool IslandContentController::DisplayPlaying() const {
    if (owner_.optimistic_active_ && AnimationClockSeconds() < owner_.optimistic_until_) {
        return owner_.optimistic_playing_;
    }
    const MediaSnapshot* snapshot = owner_.content_controller_.MediaNow();
    return snapshot != nullptr && snapshot->available && snapshot->playing;
}

void IslandContentController::SyncArtworkSpan(bool animate) {
    const MediaSnapshot* snapshot = owner_.content_controller_.MediaNow();
    const float target = snapshot != nullptr && snapshot->artwork != nullptr ? 1.0f : 0.0f;
    if (target == owner_.artwork_span_target_) {
        return;
    }
    owner_.artwork_span_target_ = target;
    owner_.artwork_span_from_ = owner_.artwork_span_;
    owner_.artwork_span_started_ = AnimationClockSeconds();
    if (!animate || !AnimationsEnabled() ||
        std::abs(owner_.artwork_span_target_ - owner_.artwork_span_) <= 0.001f) {
        // 减少动效与复位场景直接吸附，不额外驱动帧循环
        owner_.artwork_span_ = owner_.artwork_span_target_;
        return;
    }
    owner_.StartFrames();
}

double IslandContentController::DisplayDuration() const {
    const MediaSnapshot* snapshot = owner_.content_controller_.MediaNow();
    return snapshot != nullptr ? snapshot->duration_seconds : 0.0;
}

double IslandContentController::DisplayPosition() const {
    const MediaSnapshot* snapshot = owner_.content_controller_.MediaNow();
    if (snapshot == nullptr) {
        return 0.0;
    }
    const double duration = snapshot->duration_seconds;
    if (owner_.seeking_) {
        return owner_.seek_fraction_ * duration;
    }
    if (owner_.pending_seek_seconds_ >= 0.0 && AnimationClockSeconds() < owner_.pending_seek_until_) {
        return std::clamp(owner_.pending_seek_seconds_, 0.0, std::max(0.0, duration));
    }
    // 投影规则集中在一个纯函数里：界面与单测使用同一套外推与夹取语义
    return ProjectMediaPosition(*snapshot, owner_.content_controller_.DisplayPlaying(), GetTickCount64());
}

int IslandContentController::ItemCountFor(IslandTab tab) const {
    switch (tab) {
        case IslandTab::Clipboard:
            return static_cast<int>(owner_.clipboard_.entries().size());
        case IslandTab::Screenshots:
            return static_cast<int>(owner_.screenshots_.entries().size());
        case IslandTab::Files:
            return static_cast<int>(owner_.staging_.items().size());
        case IslandTab::Media:
            break;
    }
    return 0;
}

void IslandContentController::HandleTab(IslandTab tab) {
    if (!owner_.state_machine_.IsSurfaceActive() || owner_.tab_ == tab) {
        return;
    }
    owner_.input_.CancelPress();
    owner_.input_.CancelSeek();
    owner_.menu_controller_.CloseContextMenu();
    owner_.tab_ = tab;
    owner_.tab_transition_started_ = AnimationClockSeconds();
    owner_.tab_transition_active_ = AnimationsEnabled();
    owner_.scroll_velocity_ = 0.0f;
    owner_.hover_row_ = -1;
    owner_.hover_id_ = -1;
    owner_.hover_.Set(-1);
    if (tab == IslandTab::Clipboard) {
        owner_.clipboard_.RequestThumbnails();
        KillTimer(owner_.hwnd(), IslandWindow::kFilePollTimer);
    } else if (tab == IslandTab::Screenshots) {
        owner_.screenshots_.RequestThumbnails();
        KillTimer(owner_.hwnd(), IslandWindow::kFilePollTimer);
    } else if (tab == IslandTab::Files) {
        owner_.content_controller_.RequestFileIcons();
        owner_.content_controller_.PollFileStatus();
    } else {
        // 离开暂存页即停表，不在不可见页上做任何周期探测
        KillTimer(owner_.hwnd(), IslandWindow::kFilePollTimer);
    }
    owner_.state_machine_.UpdateTimelineTimer();
    owner_.Refresh();
    owner_.StartFrames();
    // 切页后指针可能已经停在新页的行上，立即建立悬停与操作可见性
    if (owner_.cursor_inside_) {
        owner_.input_.UpdateCursorHover(owner_.cursor_x_, owner_.cursor_y_);
    }
}

// 动作执行职责：把已确认的命中结果翻译成平台语义动作与用户反馈。
// 所有会改动列表的动作都在调用外部回调前先结束本窗口的按下/捕获状态，
// 避免回调同步刷新列表时留下悬空的按下目标。
void IslandContentController::HandleClipboardClick(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    // 复制是后台任务：这里只能确认命令已入队，
    // 真实写回结果由工作线程回投，成功后才点亮「已复制」
    if (!owner_.clipboard_.Copy(id)) {
        owner_.feedback_.ShowToast(L"复制失败", false);
    }
}

void IslandContentController::RemoveClipboardEntry(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    if (owner_.copied_id_ == id) {
        owner_.copied_id_ = 0;
        owner_.copied_until_ = 0.0;
    }
    const bool removed = owner_.clipboard_.Remove(id);
    owner_.feedback_.ShowToast(removed ? L"已移除" : L"移除失败", removed);
    owner_.feedback_.ArmFeedbackTimer();
    if (owner_.state_machine_.IsSurfaceActive()) {
        owner_.Refresh();
    }
}

void IslandContentController::HandleScreenshotCopy(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    if (!owner_.screenshots_.Copy(id)) {
        owner_.feedback_.ShowToast(L"复制失败", false);
    }
}

void IslandContentController::RemoveScreenshotEntry(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    if (owner_.copied_shot_id_ == id) {
        owner_.copied_shot_id_ = 0;
        owner_.copied_shot_until_ = 0.0;
    }
    const bool removed = owner_.screenshots_.Remove(id);
    owner_.feedback_.ShowToast(removed ? L"已删除截图" : L"删除失败", removed);
    owner_.feedback_.ArmFeedbackTimer();
    if (owner_.state_machine_.IsSurfaceActive()) {
        owner_.Refresh();
    }
}

void IslandContentController::ActivateHit(const IslandHit& hit) {
    switch (hit.kind) {
        case IslandHit::Kind::Expand:
            owner_.state_machine_.SetState(IslandState::Expanded);
            return;
        case IslandHit::Kind::PeekPlay:
        case IslandHit::Kind::Play: {
            const MediaSnapshot* snapshot = owner_.content_controller_.MediaNow();
            if (snapshot != nullptr && snapshot->can_toggle) {
                // 先落地命令，只有系统接受后才点亮乐观态：队列拒绝时不得假装已切换
                const bool next_playing = !owner_.content_controller_.DisplayPlaying();
                if (!owner_.media_.TogglePlayPause()) {
                    owner_.feedback_.ShowToast(L"操作失败", false);
                    return;
                }
                // 乐观反馈：图标与进度推进在点击瞬间翻转，
                // 命令与快照回读在后台完成，回读一致或超时后交还真实状态。
                owner_.optimistic_playing_ = next_playing;
                owner_.optimistic_active_ = true;
                owner_.optimistic_until_ = AnimationClockSeconds() + 1.6;
                owner_.state_machine_.UpdateTimelineTimer();
                owner_.feedback_.StartFeedbackTimer(1600);
                owner_.StartFrames();
                owner_.Refresh();
            }
            return;
        }
        case IslandHit::Kind::Tab:
            if (hit.index >= 0 && hit.index < kIslandTabCount) {
                // 用户主动切页优先于拖放临时页签：不再回退
                owner_.drag_tab_switched_ = false;
                owner_.content_controller_.HandleTab(static_cast<IslandTab>(hit.index));
            }
            return;
        case IslandHit::Kind::Previous: {
            const MediaSnapshot* snapshot = owner_.content_controller_.MediaNow();
            if (snapshot != nullptr && snapshot->can_previous && !owner_.media_.SkipPrevious()) {
                // 命令未被系统接受：保持真实快照，同时给出明确失败反馈
                owner_.feedback_.ShowToast(L"切换失败", false);
                owner_.media_.Refresh(true);
            }
            return;
        }
        case IslandHit::Kind::Next: {
            const MediaSnapshot* snapshot = owner_.content_controller_.MediaNow();
            if (snapshot != nullptr && snapshot->can_next && !owner_.media_.SkipNext()) {
                owner_.feedback_.ShowToast(L"切换失败", false);
                owner_.media_.Refresh(true);
            }
            return;
        }
        case IslandHit::Kind::Progress:
            return;
        case IslandHit::Kind::ClipboardRow: {
            const auto& entries = owner_.clipboard_.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size())) {
                owner_.content_controller_.HandleClipboardClick(entries[static_cast<size_t>(hit.index)].id);
            }
            return;
        }
        case IslandHit::Kind::ScreenshotRow: {
            // 卡片除缩略图之外的所有位置：直接复制
            const auto& entries = owner_.screenshots_.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size())) {
                owner_.content_controller_.HandleScreenshotCopy(entries[static_cast<size_t>(hit.index)].meta.id);
            }
            return;
        }
        case IslandHit::Kind::ScreenshotImage: {
            // 缩略图：交给系统默认照片查看器打开原图
            const auto& entries = owner_.screenshots_.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size()) &&
                owner_.actions_.open_path) {
                const std::wstring path =
                    owner_.screenshots_.FilePath(entries[static_cast<size_t>(hit.index)].meta.id);
                if (!path.empty()) {
                    owner_.actions_.open_path(path);
                }
            }
            return;
        }
        case IslandHit::Kind::FileCell:
            // 暂存格仅用于拖出与右键菜单操作，单击不产生持久选中态
            return;
        case IslandHit::Kind::ShellBlank:
            owner_.state_machine_.Dismiss();
            return;
        case IslandHit::Kind::ContentSurface:
        case IslandHit::Kind::DropZone:
        case IslandHit::Kind::None:
            return;
    }
}

void IslandContentController::ClearList(IslandTab tab) {
    owner_.input_.CancelPress();
    switch (tab) {
        case IslandTab::Screenshots:
            owner_.screenshots_.Clear();
            owner_.feedback_.ShowToast(L"已清空截图", true);
            break;
        case IslandTab::Files:
            if (owner_.actions_.clear_files) {
                owner_.actions_.clear_files();
            }
            owner_.feedback_.ShowToast(L"已清空暂存", true);
            break;
        case IslandTab::Clipboard:
            owner_.clipboard_.Clear();
            owner_.feedback_.ShowToast(L"已清空剪贴板", true);
            break;
        case IslandTab::Media:
            break;
    }
    if (owner_.state_machine_.IsSurfaceActive()) {
        owner_.Refresh();
    }
}

void IslandContentController::RefreshUnlessDragOut() {
    if (owner_.state_machine_.IsSurfaceActive()) {
        owner_.Refresh();
    }
}

void IslandContentController::RequestFileIcons() {
    if (!owner_.state_machine_.IsSurfaceActive()) {
        return;
    }
    // 请求尺寸随显示器 DPI 变化：去重键必须包含尺寸，
    // 否则 DPI 切换后同一路径会被误判为"已请求"而长期缺图
    const int size = owner_.geometry_.FileIconPixelSize();
    for (const auto& path : owner_.staging_.items()) {
        // 状态探测与图标提取都走后台线程，绘制只读缓存
        owner_.file_status_.Query(path);
        const std::wstring key = IconKey(path, L"", size);
        if (owner_.icons_.Peek(key)) {
            continue;
        }
        if (std::find(owner_.requested_icons_.begin(), owner_.requested_icons_.end(), key) !=
            owner_.requested_icons_.end()) {
            continue;
        }
        owner_.requested_icons_.push_back(key);
        if (owner_.actions_.ensure_file_icon) {
            owner_.actions_.ensure_file_icon(path, size);
        }
    }
}

void IslandContentController::PollFileStatus() {
    if (!owner_.state_machine_.IsSurfaceActive() || owner_.state_ != IslandState::Expanded || owner_.tab_ != IslandTab::Files ||
        owner_.dock_hidden_ > 0.5f || owner_.staging_.items().empty()) {
        KillTimer(owner_.hwnd(), IslandWindow::kFilePollTimer);
        return;
    }
    // 缓存 TTL 为 5 秒：每 2 秒询问一次即可让外部删除在 5 秒内反映到列表
    for (const auto& path : owner_.staging_.items()) {
        owner_.file_status_.Query(path);
    }
    SetTimer(owner_.hwnd(), IslandWindow::kFilePollTimer, 2000, nullptr);
}

void IslandContentController::OnMediaChanged() {
    const MediaSnapshotRef previous = owner_.media_snapshot_;
    owner_.media_snapshot_ = owner_.media_.Current();
    const MediaSnapshot* before = previous.snapshot.get();
    const MediaSnapshot* now = owner_.media_snapshot_.snapshot.get();
    // 封面槽目标跟随快照：播放中切歌的无封面/有封面切换必须连续过渡
    owner_.content_controller_.SyncArtworkSpan(owner_.state_machine_.IsSurfaceActive());
    // 快照已经反映点击结果：乐观状态立即退场，交还给真实的播放态
    if (owner_.optimistic_active_ && now != nullptr && now->playing == owner_.optimistic_playing_) {
        owner_.optimistic_active_ = false;
    }
    const bool track_changed =
        before != nullptr && now != nullptr &&
        std::abs(before->duration_seconds - now->duration_seconds) > 0.5;
    if (track_changed) {
        // 曲目已换，旧的拖动进度与待回读位置都不再适用
        owner_.input_.CancelSeek();
        owner_.pending_seek_seconds_ = -1.0;
        owner_.pending_seek_until_ = 0.0;
    } else if (owner_.pending_seek_seconds_ >= 0.0 && now != nullptr) {
        // 只有快照真正接近目标位置才交还真实进度，避免周期性旧快照把进度拉回
        if (std::abs(now->position_seconds - owner_.pending_seek_seconds_) <= 1.5) {
            owner_.pending_seek_seconds_ = -1.0;
            owner_.pending_seek_until_ = 0.0;
        }
    }
    owner_.state_machine_.UpdateTimelineTimer();
    if (owner_.state_machine_.IsSurfaceActive() && owner_.state_ == IslandState::Peek && !owner_.cursor_inside_) {
        // 速览在指针离开后不应因媒体刷新而继续占据空间
        owner_.hover_leave_armed_ = true;
        SetTimer(owner_.hwnd(), IslandWindow::kHoverLeaveTimer, island_timing::kPeekLeaveMs, nullptr);
    }
    // 播放态会改变徽记目标形态，必须推进帧循环才能看到振翅过渡
    if (owner_.state_machine_.IsSurfaceActive()) {
        owner_.StartFrames();
    }
    owner_.content_controller_.RefreshUnlessDragOut();
}

void IslandContentController::OnClipboardChanged() {
    owner_.input_.CancelPress();
    if (owner_.state_machine_.IsSurfaceActive() && owner_.state_ == IslandState::Expanded &&
        owner_.tab_ == IslandTab::Clipboard) {
        owner_.clipboard_.RequestThumbnails();
    }
    owner_.geometry_.ClampScrolls();
    if (owner_.copied_id_ != 0) {
        const auto& entries = owner_.clipboard_.entries();
        const bool exists =
            std::any_of(entries.begin(), entries.end(), [&](const ClipEntry& entry) {
                return entry.id == owner_.copied_id_;
            });
        if (!exists) {
            owner_.copied_id_ = 0;
        }
    }
    if (owner_.tab_ == IslandTab::Clipboard &&
        owner_.hover_row_ >= static_cast<int>(owner_.clipboard_.entries().size())) {
        owner_.hover_row_ = -1;
        owner_.hover_id_ = -1;
        owner_.hover_.Set(-1);
    }
    owner_.content_controller_.RefreshUnlessDragOut();
    owner_.signal_presenter_.OnCaptureNotices(owner_.clipboard_.TakeCaptureNotices());
}

void IslandContentController::OnScreenshotsChanged() {
    // 只有条目集合发生结构变化（新增、去重置顶、删除、清空）才会改变行索引，
    // 此时必须撤销仍指向旧行的按下目标；缩略图完成不应打断点击或拖动
    const std::uint64_t structure = owner_.screenshots_.structureRevision();
    if (owner_.shot_structure_revision_ != structure) {
        owner_.shot_structure_revision_ = structure;
        owner_.input_.CancelPress();
    }
    const auto results = owner_.screenshots_.TakeCopyResults();
    if (!results.empty()) {
        const double now = AnimationClockSeconds();
        for (const auto& result : results) {
            if (result.ok) {
                owner_.copied_shot_id_ = result.id;
                owner_.copied_shot_until_ = now + island_timing::kCopiedFeedbackSeconds;
                if (AnimationsEnabled() && owner_.state_machine_.IsSurfaceActive()) {
                    owner_.logo_motion_.Press(now);
                    owner_.StartFrames();
                }
            } else {
                if (owner_.copied_shot_id_ == result.id) {
                    owner_.copied_shot_id_ = 0;
                    owner_.copied_shot_until_ = 0.0;
                }
                owner_.feedback_.ShowToast(L"复制失败", false);
            }
        }
    }
    if (owner_.state_machine_.IsSurfaceActive() && owner_.state_ == IslandState::Expanded &&
        owner_.tab_ == IslandTab::Screenshots) {
        owner_.screenshots_.RequestThumbnails();
    }
    owner_.signal_presenter_.OnCaptureNotices(owner_.screenshots_.TakeCaptureNotices());
    owner_.geometry_.ClampScrolls();
    if (owner_.tab_ == IslandTab::Screenshots &&
        owner_.hover_row_ >= static_cast<int>(owner_.screenshots_.entries().size())) {
        owner_.hover_row_ = -1;
        owner_.hover_id_ = -1;
        owner_.hover_.Set(-1);
    }
    owner_.feedback_.ArmFeedbackTimer();
    owner_.content_controller_.RefreshUnlessDragOut();
}

void IslandContentController::OnStagingChanged() {
    owner_.input_.CancelPress();
    owner_.geometry_.ClampScrolls();
    // 状态探测只在暂存页可见时进行，进入页面后由周期定时器按 TTL 刷新
    owner_.content_controller_.PollFileStatus();
    // 暂存集合发生任何变化都会重排索引：悬停高亮必须重新建立，
    // 否则会继续挂在同索引的另一个文件上
    if (owner_.tab_ == IslandTab::Files) {
        owner_.hover_row_ = -1;
        owner_.hover_id_ = -1;
        owner_.hover_.Set(-1);
    }
    if (owner_.state_machine_.IsSurfaceActive() && owner_.state_ == IslandState::Expanded &&
        owner_.tab_ == IslandTab::Files) {
        owner_.content_controller_.RequestFileIcons();
    }
    owner_.content_controller_.RefreshUnlessDragOut();
}

void IslandContentController::OnImagesReady() {
    owner_.requested_icons_.clear();
    // 图标任务完成（含失败）后允许在暂存页重新请求；应用层按 30 秒节流，不会形成风暴
    if (owner_.state_machine_.IsSurfaceActive() && owner_.state_ == IslandState::Expanded &&
        owner_.tab_ == IslandTab::Files) {
        owner_.content_controller_.RequestFileIcons();
    }
    owner_.content_controller_.RefreshUnlessDragOut();
}

void IslandContentController::OnFileStatusChanged() {
    // 每次探测完成都只做一次重绘；隐藏时不产生任何渲染开销
    if (owner_.state_machine_.IsSurfaceActive()) {
        owner_.content_controller_.RefreshUnlessDragOut();
    }
}

void IslandContentController::SetAppearance(ThemeKind kind, Tone system_tone,
                                 const SceneSample& capsule_scene,
                                 const SceneSample& panel_scene, bool animate) {
    owner_.kind_ = kind;
    owner_.system_tone_ = system_tone;
    owner_.capsule_scene_ = capsule_scene;
    owner_.panel_scene_ = panel_scene;
    owner_.content_controller_.ApplyRoleTokens(animate);
}

void IslandContentController::SetSceneSample(const SceneSample& capsule_scene,
                                  const SceneSample& panel_scene, bool animate) {
    owner_.capsule_scene_ = capsule_scene;
    owner_.panel_scene_ = panel_scene;
    owner_.content_controller_.ApplyRoleTokens(animate);
}

void IslandContentController::ApplyRoleTokens(bool animate) {
    if (owner_.immersive_suppressed_ || owner_.drag_out_active_) {
        // 抑制与拖出模态期间禁止重入绘制：令牌变更留到恢复或收尾后统一应用
        owner_.theme_apply_deferred_ = true;
        return;
    }
    owner_.theme_apply_deferred_ = false;
    const bool panel = owner_.state_ == IslandState::Expanded;
    const SurfaceRole role = panel ? SurfaceRole::IslandPanel : SurfaceRole::IslandCapsule;
    const SceneSample& sample = panel ? owner_.panel_scene_ : owner_.capsule_scene_;
    const ThemeTokens tokens =
        ResolveTheme(owner_.kind_, owner_.system_tone_, role, sample, owner_.preferred_tone_);
    owner_.preferred_tone_ = tokens.tone;
    owner_.SetThemeTokens(tokens, animate);
}

void IslandContentController::OnThemeApplied(const ThemeTokens& tokens) {
    owner_.island_ = MakeIslandPaletteView(tokens);
}

void IslandContentController::OnFilePollTimer() {
    owner_.content_controller_.PollFileStatus();
}

}  // namespace gw
