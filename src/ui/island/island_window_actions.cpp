// 灵动岛动作职责：把已确认的命中结果翻译成媒体、剪贴板与暂存动作，
// 并在调用可能同步刷新列表的外部回调前结束按下与捕获状态。
#include "ui/island/island_window.h"

#include "platform/win_util.h"
#include "ui/core/frame_clock.h"

namespace gw {

// 动作执行职责：把已确认的命中结果翻译成平台语义动作与用户反馈。
// 所有会改动列表的动作都在调用外部回调前先结束本窗口的按下/捕获状态，
// 避免回调同步刷新列表时留下悬空的按下目标。
void IslandWindow::HandleClipboardClick(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    // 任何复制动作都撤销另一条目的移除确认，避免确认状态跨操作残留
    confirm_remove_id_ = 0;
    confirm_remove_until_ = 0.0;
    // 复制是后台任务：这里只能确认命令已入队，
    // 真实写回结果由工作线程回投，成功后才点亮「已复制」
    if (!clipboard_.Copy(id)) {
        ShowToast(L"复制失败", false);
    }
}

bool IslandWindow::ConfirmRemoveArmed(std::uint64_t id) const {
    return id != 0 && confirm_remove_id_ == id &&
           AnimationClockSeconds() < confirm_remove_until_;
}

bool IslandWindow::ConfirmScreenshotRemoveArmed(std::uint64_t id) const {
    return id != 0 && confirm_shot_id_ == id &&
           AnimationClockSeconds() < confirm_shot_until_;
}

void IslandWindow::HandleClipboardRemove(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    if (ConfirmRemoveArmed(id)) {
        confirm_remove_id_ = 0;
        confirm_remove_until_ = 0.0;
        if (copied_id_ == id) {
            copied_id_ = 0;
            copied_until_ = 0.0;
        }
        const bool removed = clipboard_.Remove(id);
        ShowToast(removed ? L"已移除" : L"移除失败", removed);
        ArmFeedbackTimer();
        Refresh();
        return;
    }
    // 首次点击只布防确认：条目保持原样，避免误触直接丢数据
    const double now = AnimationClockSeconds();
    confirm_remove_id_ = id;
    confirm_remove_until_ = now + island_timing::kConfirmRemoveSeconds;
    ArmFeedbackTimer();
    Refresh();
}

void IslandWindow::OnCopyCompleted() {
    const auto results = clipboard_.TakeCopyResults();
    if (results.empty()) {
        return;
    }
    const double now = AnimationClockSeconds();
    for (const auto& result : results) {
        if (result.ok) {
            copied_id_ = result.id;
            copied_until_ = now + island_timing::kCopiedFeedbackSeconds;
        } else {
            if (copied_id_ == result.id) {
                copied_id_ = 0;
                copied_until_ = 0.0;
            }
            ShowToast(L"复制失败", false);
        }
    }
    ArmFeedbackTimer();
    Refresh();
}
void IslandWindow::HandleScreenshotCopy(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    // 复制动作与删除确认互斥：撤销尚未确认的删除意图
    confirm_shot_id_ = 0;
    confirm_shot_until_ = 0.0;
    if (!screenshots_.Copy(id)) {
        ShowToast(L"复制失败", false);
    }
}

void IslandWindow::HandleScreenshotRemove(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    if (ConfirmScreenshotRemoveArmed(id)) {
        confirm_shot_id_ = 0;
        confirm_shot_until_ = 0.0;
        if (copied_shot_id_ == id) {
            copied_shot_id_ = 0;
            copied_shot_until_ = 0.0;
        }
        if (shot_open_id_ == id) {
            CloseScreenshotPreview();
        }
        const bool removed = screenshots_.Remove(id);
        ShowToast(removed ? L"已删除截图" : L"删除失败", removed);
        ArmFeedbackTimer();
        Refresh();
        return;
    }
    // 首次点击只布防确认：截图不可恢复，必须二次确认
    const double now = AnimationClockSeconds();
    confirm_shot_id_ = id;
    confirm_shot_until_ = now + island_timing::kConfirmRemoveSeconds;
    ArmFeedbackTimer();
    Refresh();
}

const ScreenshotEntry* IslandWindow::ScreenshotNow(std::uint64_t id) const {
    for (const auto& entry : screenshots_.entries()) {
        if (entry.meta.id == id) {
            return &entry;
        }
    }
    return nullptr;
}

void IslandWindow::OpenScreenshotPreview(std::uint64_t id) {
    if (id == 0 || ScreenshotNow(id) == nullptr) {
        return;
    }
    CancelPress();
    shot_open_id_ = id;
    shot_opened_at_ = AnimationClockSeconds();
    screenshots_.RequestPreview(id);
    tab_transition_started_ = AnimationClockSeconds();
    tab_transition_active_ = AnimationsEnabled();
    Refresh();
    StartFrames();
}

void IslandWindow::CloseScreenshotPreview() {
    if (shot_open_id_ == 0) {
        return;
    }
    shot_open_id_ = 0;
    if (shot_preview_identity_ != 0) {
        // 全幅预览是一次性内容：关闭即释放显存缓存，常驻缩略图不受影响
        ForgetImage(shot_preview_identity_);
        shot_preview_identity_ = 0;
    }
    screenshots_.ReleasePreviews();
    Refresh();
}

void IslandWindow::ActivateHit(const IslandHit& hit) {
    switch (hit.kind) {
        case IslandHit::Kind::Expand:
            SetState(IslandState::Expanded);
            return;
        case IslandHit::Kind::PeekPlay:
        case IslandHit::Kind::Play: {
            const MediaSnapshot* snapshot = MediaNow();
            if (snapshot != nullptr && snapshot->can_toggle) {
                // 先落地命令，只有系统接受后才点亮乐观态：队列拒绝时不得假装已切换
                const bool next_playing = !DisplayPlaying();
                if (!media_.TogglePlayPause()) {
                    ShowToast(L"操作失败", false);
                    return;
                }
                // 乐观反馈：图标与进度推进在点击瞬间翻转，
                // 命令与快照回读在后台完成，回读一致或超时后交还真实状态。
                optimistic_playing_ = next_playing;
                optimistic_active_ = true;
                optimistic_until_ = AnimationClockSeconds() + 1.6;
                UpdateTimelineTimer();
                StartFeedbackTimer(1600);
                StartFrames();
                Refresh();
            }
            return;
        }
        case IslandHit::Kind::Tab:
            if (hit.index >= 0 && hit.index < kIslandTabCount) {
                // 用户主动切页优先于拖放临时页签：不再回退
                drag_tab_switched_ = false;
                HandleTab(static_cast<IslandTab>(hit.index));
            }
            return;
        case IslandHit::Kind::Previous: {
            const MediaSnapshot* snapshot = MediaNow();
            if (snapshot != nullptr && snapshot->can_previous && !media_.SkipPrevious()) {
                // 命令未被系统接受：保持真实快照，同时给出明确失败反馈
                ShowToast(L"切换失败", false);
                media_.Refresh(true);
            }
            return;
        }
        case IslandHit::Kind::Next: {
            const MediaSnapshot* snapshot = MediaNow();
            if (snapshot != nullptr && snapshot->can_next && !media_.SkipNext()) {
                ShowToast(L"切换失败", false);
                media_.Refresh(true);
            }
            return;
        }
        case IslandHit::Kind::Progress:
            return;
        case IslandHit::Kind::Clear:
            ClearList(tab_);
            return;
        case IslandHit::Kind::ClipboardRow: {
            const auto& entries = clipboard_.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size())) {
                HandleClipboardClick(entries[static_cast<size_t>(hit.index)].id);
            }
            return;
        }
        case IslandHit::Kind::ClipboardRemove: {
            const auto& entries = clipboard_.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size())) {
                HandleClipboardRemove(entries[static_cast<size_t>(hit.index)].id);
            }
            return;
        }
        case IslandHit::Kind::ScreenshotRow: {
            const auto& entries = screenshots_.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size())) {
                OpenScreenshotPreview(entries[static_cast<size_t>(hit.index)].meta.id);
            }
            return;
        }
        case IslandHit::Kind::ScreenshotCopy: {
            const auto& entries = screenshots_.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size())) {
                HandleScreenshotCopy(entries[static_cast<size_t>(hit.index)].meta.id);
            }
            return;
        }
        case IslandHit::Kind::ScreenshotRemove: {
            const auto& entries = screenshots_.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size())) {
                HandleScreenshotRemove(entries[static_cast<size_t>(hit.index)].meta.id);
            }
            return;
        }
        case IslandHit::Kind::ScreenshotPreview:
            CloseScreenshotPreview();
            return;
        case IslandHit::Kind::ScreenshotPreviewCopy: {
            const ScreenshotEntry* entry = ScreenshotNow(shot_open_id_);
            if (entry != nullptr) {
                HandleScreenshotCopy(entry->meta.id);
            }
            return;
        }
        case IslandHit::Kind::ScreenshotPreviewOpen: {
            const ScreenshotEntry* entry = ScreenshotNow(shot_open_id_);
            if (entry != nullptr && actions_.open_path) {
                const std::wstring path = screenshots_.FilePath(entry->meta.id);
                if (!path.empty()) {
                    actions_.open_path(path);
                }
            }
            return;
        }
        case IslandHit::Kind::ScreenshotPreviewReveal: {
            const ScreenshotEntry* entry = ScreenshotNow(shot_open_id_);
            if (entry != nullptr && actions_.reveal_path) {
                const std::wstring path = screenshots_.FilePath(entry->meta.id);
                if (!path.empty()) {
                    actions_.reveal_path(path);
                }
            }
            return;
        }
        case IslandHit::Kind::ScreenshotPreviewRemove: {
            const ScreenshotEntry* entry = ScreenshotNow(shot_open_id_);
            if (entry != nullptr) {
                HandleScreenshotRemove(entry->meta.id);
            }
            return;
        }
        case IslandHit::Kind::FileRow: {
            const auto& files = staging_.items();
            if (hit.index >= 0 && hit.index < static_cast<int>(files.size())) {
                selected_file_ = files[static_cast<size_t>(hit.index)];
                Refresh();
            }
            return;
        }
        case IslandHit::Kind::FileShow: {
            const auto& files = staging_.items();
            if (hit.index >= 0 && hit.index < static_cast<int>(files.size()) &&
                actions_.reveal_path) {
                actions_.reveal_path(files[static_cast<size_t>(hit.index)]);
            }
            return;
        }
        case IslandHit::Kind::FileRemove: {
            const auto& files = staging_.items();
            if (hit.index >= 0 && hit.index < static_cast<int>(files.size())) {
                const std::wstring path = files[static_cast<size_t>(hit.index)];
                if (selected_file_ == path) {
                    selected_file_.clear();
                }
                CancelPress();
                if (actions_.remove_file) {
                    actions_.remove_file(path);
                }
            }
            return;
        }
        case IslandHit::Kind::ListSurface:
        case IslandHit::Kind::Blank:
            Dismiss();
            return;
        case IslandHit::Kind::None:
            return;
    }
}

void IslandWindow::ClearList(IslandTab tab) {
    CancelPress();
    confirm_remove_id_ = 0;
    confirm_remove_until_ = 0.0;
    confirm_shot_id_ = 0;
    confirm_shot_until_ = 0.0;
    switch (tab) {
        case IslandTab::Screenshots:
            CloseScreenshotPreview();
            screenshots_.Clear();
            ShowToast(L"已清空截图", true);
            break;
        case IslandTab::Files:
            if (actions_.clear_files) {
                actions_.clear_files();
            }
            ShowToast(L"已清空暂存", true);
            break;
        case IslandTab::Clipboard:
            clipboard_.Clear();
            ShowToast(L"已清空剪贴板", true);
            break;
        case IslandTab::Media:
            break;
    }
    Refresh();
}

}  // namespace gw
