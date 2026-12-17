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
    // 复制是后台任务：这里只能确认命令已入队，
    // 真实写回结果由工作线程回投，成功后才点亮「已复制」
    if (!clipboard_.Copy(id)) {
        ShowToast(L"复制失败", false);
    }
}

void IslandWindow::RemoveClipboardEntry(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    if (copied_id_ == id) {
        copied_id_ = 0;
        copied_until_ = 0.0;
    }
    const bool removed = clipboard_.Remove(id);
    ShowToast(removed ? L"已移除" : L"移除失败", removed);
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
    if (!screenshots_.Copy(id)) {
        ShowToast(L"复制失败", false);
    }
}

void IslandWindow::RemoveScreenshotEntry(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    if (copied_shot_id_ == id) {
        copied_shot_id_ = 0;
        copied_shot_until_ = 0.0;
    }
    const bool removed = screenshots_.Remove(id);
    ShowToast(removed ? L"已删除截图" : L"删除失败", removed);
    ArmFeedbackTimer();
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
        case IslandHit::Kind::ScreenshotRow: {
            // 卡片除缩略图之外的所有位置：直接复制
            const auto& entries = screenshots_.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size())) {
                HandleScreenshotCopy(entries[static_cast<size_t>(hit.index)].meta.id);
            }
            return;
        }
        case IslandHit::Kind::ScreenshotImage: {
            // 缩略图：交给系统默认照片查看器打开原图
            const auto& entries = screenshots_.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size()) &&
                actions_.open_path) {
                const std::wstring path =
                    screenshots_.FilePath(entries[static_cast<size_t>(hit.index)].meta.id);
                if (!path.empty()) {
                    actions_.open_path(path);
                }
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
    switch (tab) {
        case IslandTab::Screenshots:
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
