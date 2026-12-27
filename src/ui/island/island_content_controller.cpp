// 灵动岛内容控制职责：列表页签、条目动作、数据变更接入、媒体展示值与状态轮询。
#include "ui/island/island_content_controller.h"
#include "ui/island/island_window.h"

#include "platform/media/media_snapshot_policy.h"
#include "platform/media/media_source.h"
#include "platform/media/media_timeline.h"
#include "platform/storage/file_status.h"
#include "platform/shell/shell_icon.h"
#include "base/i18n/strings.h"
#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/island/island_text.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

// 标题回退链：清洗后的标题 → 来源应用名 → 未知曲目。
// 只在快照或语言变化时解析，绘制层直接读缓存。
std::wstring ResolveMediaTitleForSnapshot(const MediaSnapshot* snapshot) {
    if (snapshot == nullptr || !snapshot->available) {
        return {};
    }
    std::wstring title = island_text::ResolveMediaTitle(snapshot->title, L"");
    if (!title.empty()) {
        return title;
    }
    title = MediaSourceDisplayName(snapshot->source_app);
    return title.empty() ? std::wstring(i18n::Text(i18n::StringId::MediaUnknownTrack)) : title;
}

}  // namespace

const MediaSnapshot* IslandContentController::MediaNow() const {
    return domains_.media.media_snapshot_.snapshot.get();
}

const MediaSnapshot* IslandContentController::MediaDisplay() const {
    const MediaSnapshot* live = peers_.content_controller->MediaNow();
    if (live != nullptr && live->available) {
        return live;
    }
    // 媒体刚不可用时仍在退场：绘制继续读最后一份在场快照，相位收敛到 0 才释放
    const MediaSnapshot* outgoing = domains_.media.outgoing_snapshot_.snapshot.get();
    if (domains_.media.presence_ > 0.0001f && outgoing != nullptr && outgoing->available) {
        return outgoing;
    }
    return nullptr;
}

const MediaSnapshot* IslandContentController::MediaSwapPrevious() const {
    if (domains_.media.content_swap_ >= 0.999f) {
        return nullptr;
    }
    const MediaSnapshot* previous = domains_.media.swap_snapshot_.snapshot.get();
    return previous != nullptr && previous->available ? previous : nullptr;
}

void IslandContentController::RefreshMediaTitles() {
    domains_.media.display_title_ = ResolveMediaTitleForSnapshot(MediaDisplay());
    domains_.media.swap_title_ = ResolveMediaTitleForSnapshot(MediaSwapPrevious());
}

void IslandContentController::OnLanguageChanged() {
    // 标题回退链包含来源应用名与未知曲目词条：语言切换后必须就地重建缓存
    RefreshMediaTitles();
    host_.Invalidate();
}

bool IslandContentController::MediaPresent() const {
    const MediaSnapshot* snapshot = peers_.content_controller->MediaNow();
    return snapshot != nullptr && snapshot->available;
}

bool IslandContentController::DisplayPlaying() const {
    if (domains_.media.optimistic_active_ && AnimationClockSeconds() < domains_.media.optimistic_until_) {
        return domains_.media.optimistic_playing_;
    }
    const MediaSnapshot* snapshot = peers_.content_controller->MediaNow();
    return snapshot != nullptr && snapshot->available && snapshot->playing;
}

bool IslandContentController::DisplayPlayingVisual() const {
    const MediaSnapshot* live = peers_.content_controller->MediaNow();
    if (live != nullptr && live->available) {
        return peers_.content_controller->DisplayPlaying();
    }
    // 退场淡出期沿用展示快照的最后播放态：图标不得在淡出途中翻成暂停
    const MediaSnapshot* display = peers_.content_controller->MediaDisplay();
    return display != nullptr && display->available && display->playing;
}

void IslandContentController::SyncPlayVisual() {
    const float target = peers_.content_controller->DisplayPlayingVisual() ? 1.0f : 0.0f;
    if (domains_.media.play_visual_valid_ && target == domains_.media.play_visual_target_) {
        return;
    }
    const bool known = domains_.media.play_visual_valid_;
    domains_.media.play_visual_valid_ = true;
    domains_.media.play_visual_target_ = target;
    domains_.media.play_visual_from_ = domains_.media.play_visual_;
    domains_.media.play_visual_started_ = AnimationClockSeconds();
    if (!known || !AnimationsEnabled() ||
        std::abs(target - domains_.media.play_visual_) <= 0.001f) {
        // 首次对齐与减少动效场景直接吸附：启动时不停在中间能量档
        domains_.media.play_visual_ = target;
        domains_.media.play_visual_from_ = target;
        return;
    }
    if (peers_.state_machine->IsSurfaceActive()) {
        host_.RequestFrames();
    }
}

void IslandContentController::SyncArtworkSpan(bool animate) {
    const MediaSnapshot* snapshot = peers_.content_controller->MediaNow();
    const float target = snapshot != nullptr && snapshot->artwork != nullptr ? 1.0f : 0.0f;
    if (target == domains_.media.artwork_span_target_) {
        return;
    }
    domains_.media.artwork_span_target_ = target;
    domains_.media.artwork_span_from_ = domains_.media.artwork_span_;
    domains_.media.artwork_span_started_ = AnimationClockSeconds();
    if (!animate || !AnimationsEnabled() ||
        std::abs(domains_.media.artwork_span_target_ - domains_.media.artwork_span_) <= 0.001f) {
        // 减少动效与复位场景直接吸附，不额外驱动帧循环
        domains_.media.artwork_span_ = domains_.media.artwork_span_target_;
        return;
    }
    host_.RequestFrames();
}

void IslandContentController::SyncMediaPresence(bool animate) {
    const float target = peers_.content_controller->MediaPresent() ? 1.0f : 0.0f;
    if (target == domains_.media.presence_target_) {
        return;
    }
    domains_.media.presence_target_ = target;
    domains_.media.presence_from_ = domains_.media.presence_;
    domains_.media.presence_started_ = AnimationClockSeconds();
    domains_.media.presence_duration_ = target > 0.5f
                                            ? island_timing::kMediaPresenceInSeconds
                                            : island_timing::kMediaPresenceOutSeconds;
    // 交接上下文在目标变化瞬间采样一次并保持到过渡结束：
    // 胶囊没有旧内容可直接淡入，速览/面板存在环境内容时走顺序交接
    domains_.media.presence_handoff_ = domains_.presentation.state_ != IslandState::Compact;
    if (!animate || !AnimationsEnabled() ||
        std::abs(target - domains_.media.presence_) <= 0.001f) {
        domains_.media.presence_ = target;
        if (target <= 0.0001f) {
            domains_.media.outgoing_snapshot_ = {};
        }
        return;
    }
    if (target > 0.5f) {
        // 出现方向从文本起点接管：过渡期静态标题与收敛后的条带相位严格同源
        domains_.marquee.marquee_title_.clear();
        domains_.marquee.marquee_text_width_ = 0.0f;
        domains_.marquee.ResetPhase(AnimationClockSeconds());
        domains_.media.content_swap_ = 1.0f;
        domains_.media.swap_snapshot_ = {};
    }
    host_.RequestFrames();
}

double IslandContentController::DisplayDuration() const {
    const MediaSnapshot* snapshot = peers_.content_controller->MediaDisplay();
    return snapshot != nullptr ? snapshot->duration_seconds : 0.0;
}

double IslandContentController::DisplayPosition() const {
    const MediaSnapshot* snapshot = peers_.content_controller->MediaDisplay();
    if (snapshot == nullptr) {
        return 0.0;
    }
    const double duration = snapshot->duration_seconds;
    if (domains_.gesture.seeking_) {
        return domains_.gesture.seek_fraction_ * duration;
    }
    if (domains_.media.pending_seek_seconds_ >= 0.0 && AnimationClockSeconds() < domains_.media.pending_seek_until_) {
        return std::clamp(domains_.media.pending_seek_seconds_, 0.0, std::max(0.0, duration));
    }
    // 退场淡出期没有 live 快照：进度冻结在最后位置，不继续外推也不跳回 0
    const MediaSnapshot* live = peers_.content_controller->MediaNow();
    const bool playing = live != nullptr && live->available && peers_.content_controller->DisplayPlaying();
    // 投影规则集中在一个纯函数里：界面与单测使用同一套外推与夹取语义
    return ProjectMediaPosition(*snapshot, playing, GetTickCount64());
}

int IslandContentController::ItemCountFor(IslandTab tab) const {
    switch (tab) {
        case IslandTab::Clipboard:
            return static_cast<int>(services_.clipboard.entries().size());
        case IslandTab::Screenshots:
            return static_cast<int>(services_.screenshots.entries().size());
        case IslandTab::Files:
            return static_cast<int>(services_.staging.items().size());
        case IslandTab::Media:
            break;
    }
    return 0;
}

void IslandContentController::HandleTab(IslandTab tab) {
    if (!peers_.state_machine->IsSurfaceActive() || domains_.content.tab_ == tab) {
        return;
    }
    peers_.input->CancelPress();
    peers_.input->CancelSeek();
    peers_.menu_controller->CloseContextMenu();
    domains_.content.tab_ = tab;
    // 页签切换即失效键盘焦点：索引属于旧页，保留会指向错误条目
    domains_.gesture.keyboard_index_ = -1;
    domains_.content.tab_transition_started_ = AnimationClockSeconds();
    domains_.content.tab_transition_active_ = AnimationsEnabled();
    domains_.content.scroll_velocity_ = 0.0f;
    domains_.gesture.hover_row_ = -1;
    domains_.gesture.hover_id_ = -1;
    domains_.gesture.hover_.Set(-1);
    if (tab == IslandTab::Clipboard) {
        services_.clipboard.RequestThumbnails();
        KillTimer(host_.window_handle(), island_timers::kFilePoll);
    } else if (tab == IslandTab::Screenshots) {
        services_.screenshots.RequestThumbnails();
        KillTimer(host_.window_handle(), island_timers::kFilePoll);
    } else if (tab == IslandTab::Files) {
        peers_.content_controller->RequestFileIcons();
        peers_.content_controller->PollFileStatus();
    } else {
        // 离开暂存页即停表，不在不可见页上做任何周期探测
        KillTimer(host_.window_handle(), island_timers::kFilePoll);
    }
    peers_.state_machine->UpdateTimelineTimer();
    host_.Invalidate();
    host_.RequestFrames();
    // 切页后指针可能已经停在新页的行上，立即建立悬停与操作可见性
    if (domains_.gesture.cursor_inside_) {
        peers_.input->UpdateCursorHover(domains_.gesture.cursor_x_, domains_.gesture.cursor_y_);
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
    // 阻塞性：Copy 只投递写剪贴板任务，界面线程等待预算为 0；写回在工作线程完成
    if (!services_.clipboard.Copy(id)) {
        peers_.feedback->ShowToast(i18n::StringId::ToastCopyFailed, false);
    }
}

void IslandContentController::RemoveClipboardEntry(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    if (domains_.feedback.copied_id_ == id) {
        domains_.feedback.copied_id_ = 0;
        domains_.feedback.copied_until_ = 0.0;
    }
    // 阻塞性：Remove 只提交删除与索引刷新，索引写盘由 IndexWriter 在租约内异步完成
    const bool removed = services_.clipboard.Remove(id);
    peers_.feedback->ShowToast(removed ? i18n::StringId::ToastRemoved
                                       : i18n::StringId::ToastRemoveFailed,
                               removed);
    peers_.feedback->ArmFeedbackTimer();
    if (peers_.state_machine->IsSurfaceActive()) {
        host_.Invalidate();
    }
}

void IslandContentController::HandleScreenshotCopy(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    // 阻塞性：截图复制按相对文件名投递后台写回，界面线程不读盘、不等待
    if (!services_.screenshots.Copy(id)) {
        peers_.feedback->ShowToast(i18n::StringId::ToastCopyFailed, false);
    }
}

void IslandContentController::RemoveScreenshotEntry(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    if (domains_.feedback.copied_shot_id_ == id) {
        domains_.feedback.copied_shot_id_ = 0;
        domains_.feedback.copied_shot_until_ = 0.0;
    }
    // 阻塞性：Remove 只提交删除与索引刷新，回收与索引写盘均由后台承担
    const bool removed = services_.screenshots.Remove(id);
    peers_.feedback->ShowToast(removed ? i18n::StringId::ToastScreenshotDeleted
                                       : i18n::StringId::ToastDeleteFailed,
                               removed);
    peers_.feedback->ArmFeedbackTimer();
    if (peers_.state_machine->IsSurfaceActive()) {
        host_.Invalidate();
    }
}

void IslandContentController::ActivateHit(const IslandHit& hit) {
    switch (hit.kind) {
        case IslandHit::Kind::Expand:
            peers_.state_machine->SetState(IslandState::Expanded);
            return;
        case IslandHit::Kind::PeekPlay:
        case IslandHit::Kind::Play: {
            const MediaSnapshot* snapshot = peers_.content_controller->MediaNow();
            if (snapshot != nullptr && snapshot->can_toggle) {
                // 先落地命令，只有系统接受后才点亮乐观态：队列拒绝时不得假装已切换
                const bool next_playing = !peers_.content_controller->DisplayPlaying();
                if (!services_.media.TogglePlayPause()) {
                    peers_.feedback->ShowToast(i18n::StringId::ToastActionFailed, false);
                    return;
                }
                // 乐观反馈：图标与进度推进在点击瞬间翻转，
                // 命令与快照回读在后台完成，回读一致或超时后交还真实状态。
                domains_.media.optimistic_playing_ = next_playing;
                domains_.media.optimistic_active_ = true;
                domains_.media.optimistic_until_ = AnimationClockSeconds() + 1.6;
                // 乐观态同时驱动跳动能量：点击瞬间就开始跳动与静止的交接，
                // 不必等系统回读快照，避免指示滞后于操作
                peers_.content_controller->SyncPlayVisual();
                peers_.state_machine->UpdateTimelineTimer();
                peers_.feedback->StartFeedbackTimer(1600);
                host_.RequestFrames();
                host_.Invalidate();
            }
            return;
        }
        case IslandHit::Kind::Tab:
            if (hit.index >= 0 && hit.index < kIslandTabCount) {
                // 用户主动切页优先于拖放临时页签：不再回退
                domains_.drop.drag_tab_switched_ = false;
                peers_.content_controller->HandleTab(static_cast<IslandTab>(hit.index));
            }
            return;
        case IslandHit::Kind::Previous: {
            const MediaSnapshot* snapshot = peers_.content_controller->MediaNow();
            if (snapshot != nullptr && snapshot->can_previous && !services_.media.SkipPrevious()) {
                // 命令未被系统接受：保持真实快照，同时给出明确失败反馈
                peers_.feedback->ShowToast(i18n::StringId::ToastTrackSwitchFailed, false);
                services_.media.Refresh();
            }
            return;
        }
        case IslandHit::Kind::Next: {
            const MediaSnapshot* snapshot = peers_.content_controller->MediaNow();
            if (snapshot != nullptr && snapshot->can_next && !services_.media.SkipNext()) {
                peers_.feedback->ShowToast(i18n::StringId::ToastTrackSwitchFailed, false);
                services_.media.Refresh();
            }
            return;
        }
        case IslandHit::Kind::Progress:
            return;
        case IslandHit::Kind::ClipboardRow: {
            const auto& entries = services_.clipboard.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size())) {
                peers_.content_controller->HandleClipboardClick(entries[static_cast<size_t>(hit.index)].id);
            }
            return;
        }
        case IslandHit::Kind::ScreenshotRow: {
            // 卡片除缩略图之外的所有位置：直接复制
            const auto& entries = services_.screenshots.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size())) {
                peers_.content_controller->HandleScreenshotCopy(entries[static_cast<size_t>(hit.index)].meta.id);
            }
            return;
        }
        case IslandHit::Kind::ScreenshotImage: {
            // 缩略图：交给系统默认照片查看器打开原图
            const auto& entries = services_.screenshots.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size()) &&
                services_.actions->open_path) {
                const std::wstring path =
                    services_.screenshots.FilePath(entries[static_cast<size_t>(hit.index)].meta.id);
                if (!path.empty()) {
                    services_.actions->open_path(path);
                }
            }
            return;
        }
        case IslandHit::Kind::FileCell:
            // 暂存格仅用于拖出与右键菜单操作，单击不产生持久选中态
            return;
        case IslandHit::Kind::ShellBlank:
            peers_.state_machine->Dismiss();
            return;
        case IslandHit::Kind::ContentSurface:
        case IslandHit::Kind::DropZone:
        case IslandHit::Kind::None:
            return;
    }
}

void IslandContentController::ClearList(IslandTab tab) {
    peers_.input->CancelPress();
    switch (tab) {
        case IslandTab::Screenshots:
            services_.screenshots.Clear();
            peers_.feedback->ShowToast(i18n::StringId::ToastScreenshotsCleared, true);
            break;
        case IslandTab::Files:
            if (services_.actions->clear_files) {
                services_.actions->clear_files();
            }
            peers_.feedback->ShowToast(i18n::StringId::ToastStagingCleared, true);
            break;
        case IslandTab::Clipboard:
            services_.clipboard.Clear();
            peers_.feedback->ShowToast(i18n::StringId::ToastClipboardCleared, true);
            break;
        case IslandTab::Media:
            break;
    }
    if (peers_.state_machine->IsSurfaceActive()) {
        host_.Invalidate();
    }
}

void IslandContentController::RefreshUnlessDragOut() {
    if (peers_.state_machine->IsSurfaceActive()) {
        host_.Invalidate();
    }
}

void IslandContentController::RequestFileIcons() {
    if (!peers_.state_machine->IsSurfaceActive()) {
        return;
    }
    // 请求尺寸随显示器 DPI 变化：去重键必须包含尺寸，
    // 否则 DPI 切换后同一路径会被误判为"已请求"而长期缺图
    const int size = peers_.geometry->FileIconPixelSize();
    for (const auto& path : services_.staging.items()) {
        // 状态探测与图标提取都走后台线程，绘制只读缓存
        services_.file_status.Query(path);
        const std::wstring key = IconKey(path, L"", size);
        if (services_.icons.Peek(key)) {
            continue;
        }
        if (std::find(domains_.content.requested_icons_.begin(), domains_.content.requested_icons_.end(), key) !=
            domains_.content.requested_icons_.end()) {
            continue;
        }
        domains_.content.requested_icons_.push_back(key);
        if (services_.actions->ensure_file_icon) {
            services_.actions->ensure_file_icon(path, size);
        }
    }
}

void IslandContentController::PollFileStatus() {
    if (!peers_.state_machine->IsSurfaceActive() || domains_.presentation.state_ != IslandState::Expanded || domains_.content.tab_ != IslandTab::Files ||
        domains_.presentation.dock_hidden_ > 0.5f || services_.staging.items().empty()) {
        KillTimer(host_.window_handle(), island_timers::kFilePoll);
        return;
    }
    // 缓存 TTL 为 5 秒：每 2 秒询问一次即可让外部删除在 5 秒内反映到列表
    for (const auto& path : services_.staging.items()) {
        services_.file_status.Query(path);
    }
    SetTimer(host_.window_handle(), island_timers::kFilePoll, 2000, nullptr);
}

void IslandContentController::OnMediaChanged() {
    const MediaSnapshotRef previous = domains_.media.media_snapshot_;
    domains_.media.media_snapshot_ = services_.media.Current();
    const MediaSnapshot* before = previous.snapshot.get();
    const MediaSnapshot* now = domains_.media.media_snapshot_.snapshot.get();
    const bool before_live = before != nullptr && before->available;
    const bool now_live = now != nullptr && now->available;
    // 换曲交接：只有双方在场且相位稳定时启动，避免与在场交接在同一画面叠画
    if (before_live && now_live && peers_.state_machine->IsSurfaceActive() &&
        domains_.media.presence_ >= 0.999f && domains_.media.content_swap_ >= 0.999f &&
        AnimationsEnabled() && MediaContentIdentityChanged(*before, *now)) {
        domains_.media.swap_snapshot_ = previous;
        domains_.media.content_swap_ = 0.0f;
        domains_.media.content_swap_started_ = AnimationClockSeconds();
        // 过渡期新旧标题按各自相位交叉淡化：旧标题从冻结相位退场，
        // 新标题从起点入场；收敛后条带从新标题起点接管
    }
    // 媒体退场：保留最后一份在场快照供相位淡出，收敛到 0 时才释放
    if (before_live && !now_live) {
        domains_.media.outgoing_snapshot_ = previous;
        domains_.media.swap_snapshot_ = {};
        domains_.media.content_swap_ = 1.0f;
    } else if (!before_live && now_live) {
        // 重新在场：退场残影立即作废，相位从当前值反向接续
        domains_.media.outgoing_snapshot_ = {};
    }
    // 快照或换曲关系已更新：标题缓存只在此刻与语言切换时重建
    RefreshMediaTitles();
    peers_.content_controller->SyncMediaPresence(peers_.state_machine->IsSurfaceActive());
    // 身份槽封面接管目标跟随快照：播放中切歌的无封面/有封面切换必须连续过渡
    peers_.content_controller->SyncArtworkSpan(peers_.state_machine->IsSurfaceActive());
    // 播放键指示形态跟随播放态：暂停/播放切换走显式形态交接
    peers_.content_controller->SyncPlayVisual();
    // 快照已经反映点击结果：乐观状态立即退场，交还给真实的播放态
    if (domains_.media.optimistic_active_ && now != nullptr && now->playing == domains_.media.optimistic_playing_) {
        domains_.media.optimistic_active_ = false;
    }
    const bool track_changed =
        before != nullptr && now != nullptr &&
        std::abs(before->duration_seconds - now->duration_seconds) > 0.5;
    if (track_changed) {
        // 曲目已换，旧的拖动进度与待回读位置都不再适用
        peers_.input->CancelSeek();
        domains_.media.pending_seek_seconds_ = -1.0;
        domains_.media.pending_seek_until_ = 0.0;
    } else if (domains_.media.pending_seek_seconds_ >= 0.0 && now != nullptr) {
        // 只有快照真正接近目标位置才交还真实进度，避免周期性旧快照把进度拉回
        if (std::abs(now->position_seconds - domains_.media.pending_seek_seconds_) <= 1.5) {
            domains_.media.pending_seek_seconds_ = -1.0;
            domains_.media.pending_seek_until_ = 0.0;
        }
    }
    peers_.state_machine->UpdateTimelineTimer();
    if (peers_.state_machine->IsSurfaceActive() && domains_.presentation.state_ == IslandState::Peek && !domains_.gesture.cursor_inside_) {
        // 速览在指针离开后不应因媒体刷新而继续占据空间
        domains_.gesture.hover_leave_armed_ = true;
        SetTimer(host_.window_handle(), island_timers::kHoverLeave, island_timing::kPeekLeaveMs, nullptr);
    }
    // 播放态会改变徽记目标形态，必须推进帧循环才能看到振翅过渡
    if (peers_.state_machine->IsSurfaceActive()) {
        host_.RequestFrames();
    }
    // 媒体出现或开始播放是展示边沿：壳体若停在边缘条必须立即唤回，
    // 不能等一秒一次的闲置看护，否则打开音乐后观感上仍是延迟出现
    if (now != nullptr && now->available && peers_.content_controller->DisplayPlaying()) {
        peers_.state_machine->RevealFromTop();
    }
    peers_.content_controller->RefreshUnlessDragOut();
}

void IslandContentController::OnClipboardChanged() {
    peers_.input->CancelPress();
    if (peers_.state_machine->IsSurfaceActive() && domains_.presentation.state_ == IslandState::Expanded &&
        domains_.content.tab_ == IslandTab::Clipboard) {
        services_.clipboard.RequestThumbnails();
    }
    peers_.geometry->ClampScrolls();
    if (domains_.feedback.copied_id_ != 0) {
        const auto& entries = services_.clipboard.entries();
        const bool exists =
            std::any_of(entries.begin(), entries.end(), [&](const ClipEntry& entry) {
                return entry.id == domains_.feedback.copied_id_;
            });
        if (!exists) {
            domains_.feedback.copied_id_ = 0;
        }
    }
    if (domains_.content.tab_ == IslandTab::Clipboard &&
        domains_.gesture.hover_row_ >= static_cast<int>(services_.clipboard.entries().size())) {
        domains_.gesture.hover_row_ = -1;
        domains_.gesture.hover_id_ = -1;
        domains_.gesture.hover_.Set(-1);
    }
    peers_.content_controller->RefreshUnlessDragOut();
    peers_.signal_presenter->OnCaptureNotices(services_.clipboard.TakeCaptureNotices());
}

void IslandContentController::OnScreenshotsChanged() {
    // 只有条目集合发生结构变化（新增、去重置顶、删除、清空）才会改变行索引，
    // 此时必须撤销仍指向旧行的按下目标；缩略图完成不应打断点击或拖动
    const std::uint64_t structure = services_.screenshots.structureRevision();
    if (domains_.content.shot_structure_revision_ != structure) {
        domains_.content.shot_structure_revision_ = structure;
        peers_.input->CancelPress();
    }
    const auto results = services_.screenshots.TakeCopyResults();
    if (!results.empty()) {
        const double now = AnimationClockSeconds();
        for (const auto& result : results) {
            if (result.ok) {
                domains_.feedback.copied_shot_id_ = result.id;
                domains_.feedback.copied_shot_until_ = now + island_timing::kCopiedFeedbackSeconds;
                if (AnimationsEnabled() && peers_.state_machine->IsSurfaceActive()) {
                    domains_.presentation.logo_motion_.Press(now);
                    host_.RequestFrames();
                }
            } else {
                if (domains_.feedback.copied_shot_id_ == result.id) {
                    domains_.feedback.copied_shot_id_ = 0;
                    domains_.feedback.copied_shot_until_ = 0.0;
                }
                peers_.feedback->ShowToast(i18n::StringId::ToastCopyFailed, false);
            }
        }
    }
    if (peers_.state_machine->IsSurfaceActive() && domains_.presentation.state_ == IslandState::Expanded &&
        domains_.content.tab_ == IslandTab::Screenshots) {
        services_.screenshots.RequestThumbnails();
    }
    peers_.signal_presenter->OnCaptureNotices(services_.screenshots.TakeCaptureNotices());
    peers_.geometry->ClampScrolls();
    if (domains_.content.tab_ == IslandTab::Screenshots &&
        domains_.gesture.hover_row_ >= static_cast<int>(services_.screenshots.entries().size())) {
        domains_.gesture.hover_row_ = -1;
        domains_.gesture.hover_id_ = -1;
        domains_.gesture.hover_.Set(-1);
    }
    peers_.feedback->ArmFeedbackTimer();
    peers_.content_controller->RefreshUnlessDragOut();
}

void IslandContentController::OnStagingChanged() {
    peers_.input->CancelPress();
    peers_.geometry->ClampScrolls();
    // 状态探测只在暂存页可见时进行，进入页面后由周期定时器按 TTL 刷新
    peers_.content_controller->PollFileStatus();
    // 暂存集合发生任何变化都会重排索引：悬停高亮必须重新建立，
    // 否则会继续挂在同索引的另一个文件上
    if (domains_.content.tab_ == IslandTab::Files) {
        domains_.gesture.hover_row_ = -1;
        domains_.gesture.hover_id_ = -1;
        domains_.gesture.hover_.Set(-1);
    }
    if (peers_.state_machine->IsSurfaceActive() && domains_.presentation.state_ == IslandState::Expanded &&
        domains_.content.tab_ == IslandTab::Files) {
        peers_.content_controller->RequestFileIcons();
    }
    peers_.content_controller->RefreshUnlessDragOut();
}

void IslandContentController::OnImagesReady() {
    domains_.content.requested_icons_.clear();
    // 图标任务完成（含失败）后允许在暂存页重新请求；应用层按 30 秒节流，不会形成风暴
    if (peers_.state_machine->IsSurfaceActive() && domains_.presentation.state_ == IslandState::Expanded &&
        domains_.content.tab_ == IslandTab::Files) {
        peers_.content_controller->RequestFileIcons();
    }
    peers_.content_controller->RefreshUnlessDragOut();
}

void IslandContentController::OnFileStatusChanged() {
    // 每次探测完成都只做一次重绘；隐藏时不产生任何渲染开销
    if (peers_.state_machine->IsSurfaceActive()) {
        peers_.content_controller->RefreshUnlessDragOut();
    }
}

void IslandContentController::SetAppearance(ThemeKind kind, Tone system_tone, bool animate) {
    domains_.appearance.kind_ = kind;
    domains_.appearance.system_tone_ = system_tone;
    peers_.content_controller->ApplyTokens(animate);
}

void IslandContentController::ApplyTokens(bool animate) {
    if (domains_.presentation.immersive_suppressed_ || domains_.drop.drag_out_active_) {
        // 抑制与拖出模态期间禁止重入绘制：令牌变更留到恢复或收尾后统一应用
        domains_.presentation.theme_apply_deferred_ = true;
        return;
    }
    domains_.presentation.theme_apply_deferred_ = false;
    // 灵动岛只有一套材质：胶囊、速览与展开面板共用同一表面角色，不随形态切换令牌。
    // 系统高对比开启时材质退化为系统色，状态改由字重、文案与描边承担。
    const ThemeTokens tokens = ResolveSystemTheme(domains_.appearance.kind_,
                                                  domains_.appearance.system_tone_,
                                                  SurfaceRole::IslandCapsule);
    host_.ApplyThemeTokens(tokens, animate);
}

void IslandContentController::OnThemeApplied(const ThemeTokens& tokens) {
    domains_.appearance.island_ = MakeIslandPaletteView(tokens);
}

void IslandContentController::OnSystemResume() {
    const double now = AnimationClockSeconds();
    domains_.media.SettleAfterResume(now);
    RefreshMediaTitles();
    // 页签切换在睡眠期间不补间：直接收敛到目标页签的静态布局
    domains_.content.tab_transition_active_ = false;
    domains_.content.tab_transition_started_ = 0.0;
    host_.Invalidate();
}

void IslandContentController::OnFilePollTimer() {
    peers_.content_controller->PollFileStatus();
}

}  // namespace gw
