// 灵动岛拖出职责：把暂存格的按住-外拖手势翻译成一次 OLE 拖拽会话。
// 拖拽期间 OLE 在本线程模态循环内重入分发消息，因此拖出态决定
// 自身拖放目标拦截、外部点击关闭抑制与悬停刷新的去留。
// 本文件在拖出前后绝不执行任何跨进程外壳调用：取图只读缓存，
// 原数据确认由应用层在工作线程收尾，界面线程在会话结束后立即恢复。
#include "ui/island/island_window.h"

#include "platform/drag_source.h"
#include "platform/file_status.h"
#include "platform/shell_icon.h"
#include "ui/core/drag_image.h"
#include "ui/core/frame_clock.h"
#include "ui/island/island_draw_util.h"

namespace gw {
namespace {

// 触摸与笔以提升后的鼠标消息进入窗口，OLE 拖放在这类输入下起落不可靠；
// 本次手势直接否决拖出并回落到滚动，而逐帧重复尝试会粘死滚动
bool TouchOrPenInput() {
    const LPARAM extra = GetMessageExtraInfo();
    return (extra & 0xFFFFFF00) == 0xFF515700;
}

// 拖出会话标志的作用域守卫：Run 内部任何提前返回都不能让标志残留，
// 否则自身拖入会被永久拦截、面板外部点击也会永久失效
struct DragOutFlagGuard {
    bool& flag;
    explicit DragOutFlagGuard(bool& value) : flag(value) { flag = true; }
    ~DragOutFlagGuard() { flag = false; }
    DragOutFlagGuard(const DragOutFlagGuard&) = delete;
    DragOutFlagGuard& operator=(const DragOutFlagGuard&) = delete;
};

}  // namespace

bool IslandWindow::TryBeginDragOut() {
    if (immersive_suppressed_ || TouchOrPenInput()) {
        return false;
    }
    // CancelPress 会清空按下快照：路径必须先落到局部量
    const std::wstring path = pressed_file_;
    if (path.empty()) {
        return false;
    }
    if (file_status_.Peek(path) == FileStatusCache::State::Missing) {
        ShowToast(L"源文件已失效", false);
        CancelPress();
        Refresh();
        return true;
    }
    CancelPress();
    // 滚动惯性会把列表从指针下滑走，拖拽锚点必须冻结在当前行
    scroll_velocity_ = 0.0f;
    DragOutResult result = DragOutResult::Cancelled;
    bool source_delete_required = false;
    {
        DragOutFlagGuard guard(drag_out_active_);
        // 进入 OLE 模态循环前先停表：拖放期间帧循环不得步进主题/呈现并触发渲染，
        // 收尾的 Refresh/StartFrames 会恢复推进并补结算延迟的令牌变更
        StopFrames();
        hover_id_ = -1;
        hover_row_ = -1;
        hover_.Set(-1);
        DragOutSession session({path});
        // 拖拽影像只读缓存像素：界面线程的任何同步外壳取图都会冻结拖出起点。
        // 未命中时离屏合成占位影像（真实图标通常已由暂存页提取就绪），
        // 同时补发一次后台提取，下一次拖出即命中真实图标
        const int icon_size = FileIconPixelSize();
        const std::wstring icon_key = IconKey(path, L"", icon_size);
        ImageRef icon = icons_.Peek(icon_key);
        const bool folder = file_status_.Peek(path) == FileStatusCache::State::Folder;
        if (!icon && actions_.ensure_file_icon) {
            actions_.ensure_file_icon(path, icon_size);
        }
        // 文件名文字与暂存格同源：显示完整文件名与后缀
        const drag_image::DragGhost ghost = drag_image::ComposeFileDragImage(
            graphics_, icon, island_draw::FileDisplayName(path), folder, icon_size);
        if (ghost.image) {
            result = session.Run(ghost.image, ghost.offset);
        } else {
            // 合成失败（图形设备不可用）退回裸图标像素，光标锚定其中心
            const POINT center{icon_size / 2, icon_size / 2};
            result = session.Run(icon, center);
        }
        source_delete_required = session.MoveAcknowledged();
    }
    // 模态循环内到达的抑制、恢复、隐藏与关机边沿在收口统一结算。
    ApplyDeferredPresentation();
    if (IsSurfaceActive()) {
        if (theme_apply_deferred_) {
            // 延迟令牌在模态循环外一次应用，不启动额外动画与帧。
            ApplyRoleTokens(false);
        }
        Refresh();
        // 拖拽期间帧循环已停止：收尾即恢复，待呈现的提示与悬停过渡立即接管
        StartFrames();
        PumpSignal(AnimationClockSeconds());
    }
    // finalize_move 始终提交：数据去留与界面活跃度解耦
    if (result == DragOutResult::Move && actions_.finalize_move) {
        // 目标已声明移动：原数据确认与外壳删除全部在工作线程收尾，
        // 条目在确认不在原处后才移除，界面此刻立即恢复响应
        actions_.finalize_move(path, source_delete_required);
    } else if (result == DragOutResult::Failed) {
        ShowToast(L"未能确认拖出结果", false);
    }
    // 拖拽期间本窗口收不到移动消息，返回后必须按真实指针重新采样式悬停
    ResetMouseTracking();
    if (IsSurfaceActive() && presence() == Presence::Shown &&
        state_ == IslandState::Expanded) {
        POINT cursor{};
        GetCursorPos(&cursor);
        ScreenToClient(hwnd(), &cursor);
        RECT client{};
        GetClientRect(hwnd(), &client);
        const float unit = static_cast<float>(dpi());
        cursor_x_ = static_cast<float>(cursor.x) * 96.0f / unit;
        cursor_y_ = static_cast<float>(cursor.y) * 96.0f / unit;
        cursor_inside_ =
            cursor.x >= 0 && cursor.y >= 0 && cursor.x < client.right && cursor.y < client.bottom;
        if (cursor_inside_) {
            UpdateCursorHover(cursor_x_, cursor_y_);
        }
    } else {
        cursor_inside_ = false;
    }
    idle_from_ = AnimationClockSeconds();
    if (actions_.drag_out_finished) {
        actions_.drag_out_finished();
    }
    return true;
}

void IslandWindow::NotifyMoveFinalized(bool moved) {
    // 条目去留由应用层按确认结果决定：这里只负责结果反馈与列表收敛
    ShowToast(moved ? L"已移出" : L"未能确认拖出结果", moved);
    OnStagingChanged();
}

}  // namespace gw
