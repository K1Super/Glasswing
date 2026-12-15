// 灵动岛数据职责：把平台快照与变更通知收敛为一次受控重绘，
// 不参与形变、输入判定与动作执行。
#include "ui/island/island_window.h"

#include "platform/file_status.h"
#include "platform/shell_icon.h"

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
    if (hover_row_ >= static_cast<int>(clipboard_.entries().size())) {
        hover_row_ = -1;
        hover_id_ = -1;
        hover_.Set(-1);
    }
    Refresh();
}

void IslandWindow::OnStagingChanged() {
    CancelPress();
    ClampScrolls();
    for (const auto& path : staging_.items()) {
        file_status_.Query(path);
    }
    if (!selected_file_.empty() &&
        std::find(staging_.items().begin(), staging_.items().end(), selected_file_) ==
            staging_.items().end()) {
        selected_file_.clear();
    }
    if (hover_row_ >= static_cast<int>(staging_.items().size())) {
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

void IslandWindow::SetTheme(Theme theme) {
    if (theme_ == theme) {
        return;
    }
    theme_ = theme;
    island_ = MakeIslandPalette(theme_);
    Refresh();
}

}  // namespace gw
