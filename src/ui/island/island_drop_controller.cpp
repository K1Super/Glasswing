// 灵动岛拖放职责：OLE 拖入目标与拖出会话。
// 路径解析与可接受判定在平台层，落盘动作由应用层注入。
#include "ui/island/island_drop_controller.h"
#include "ui/island/island_window.h"

#include "platform/dragdrop/drag_source.h"
#include "platform/dragdrop/drop_paths.h"
#include "platform/storage/file_status.h"
#include "platform/shell/shell_icon.h"
#include "ui/core/render/drag_image.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/island/island_draw_util.h"
#include "base/log.h"

#include <oleidl.h>

#include <atomic>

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

// OLE 拖放目标只负责把系统拖放协议翻译成窗口语义，
// 路径过滤、可接受判定与落盘动作都由窗口层统一处理。
class IslandDropTarget : public IDropTarget {
public:
    IslandDropTarget(IslandDropController& controller, IslandWindow& owner)
        : controller_(controller), owner_(owner) {}

    void Detach() { detached_ = true; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (object == nullptr) {
            return E_INVALIDARG;
        }
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *object = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(++references_);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = static_cast<ULONG>(--references_);
        if (count == 0) {
            delete this;
        }
        return count;
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data,
                                        DWORD,
                                        POINTL point,
                                        DWORD* effect) override {
        // 自身拖出与会话抑制期间必须拒绝：不得当成外部拖入或重新暂存
        if (RejectsDrag(true)) {
            if (effect != nullptr) {
                *effect = DROPEFFECT_NONE;
            }
            return S_OK;
        }
        paths_ = PathsFromDataObject(data);
        acceptable_ = !paths_.empty();
        if (!detached_ && acceptable_) {
            controller_.ExternalDragEnter(paths_);
            controller_.ExternalDragOver(POINT{point.x, point.y}, true);
        }
        if (effect != nullptr) {
            *effect = acceptable_ ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL point, DWORD* effect) override {
        if (RejectsDrag(false)) {
            if (effect != nullptr) {
                *effect = DROPEFFECT_NONE;
            }
            return S_OK;
        }
        if (!detached_ && acceptable_) {
            controller_.ExternalDragOver(POINT{point.x, point.y}, true);
        }
        if (effect != nullptr) {
            *effect = acceptable_ ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        // 被拒绝会话的离开不改变任何拖入状态：进入时从未登记过
        if (RejectsDrag(false)) {
            return S_OK;
        }
        if (!detached_) {
            controller_.ExternalDragLeave();
        }
        paths_.clear();
        acceptable_ = false;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject*, DWORD, POINTL point, DWORD* effect) override {
        if (RejectsDrag(false)) {
            if (effect != nullptr) {
                *effect = DROPEFFECT_NONE;
            }
            return S_OK;
        }
        if (!detached_) {
            controller_.ExternalDrop(POINT{point.x, point.y}, acceptable_);
        }
        if (effect != nullptr) {
            *effect = acceptable_ ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        }
        paths_.clear();
        acceptable_ = false;
        return S_OK;
    }

private:
    ~IslandDropTarget() = default;

    // 拖出在本线程模态阻塞，期间不存在外部拖入：拖出态即自身拖拽；
    // 抑制期拒绝任何新拖入；抑制解除后的后续回调也必须校验窗口侧会话仍有效，
    // 避免复用 SuspendForImmersive 清空的旧缓存。四个入口统一清空残留数据。
    bool RejectsDrag(bool entering) {
        if (!detached_ &&
            (owner_.DragOutActive() || owner_.ImmersiveSuppressed() ||
             (!entering && !controller_.DropActive()))) {
            paths_.clear();
            acceptable_ = false;
            return true;
        }
        return false;
    }

    std::atomic<ULONG> references_{1};
    IslandDropController& controller_;
    IslandWindow& owner_;
    bool detached_{false};
    std::vector<std::wstring> paths_;
    bool acceptable_{false};
};

bool IslandDropController::TryBeginDragOut() {
    if (owner_.immersive_suppressed_ || TouchOrPenInput()) {
        return false;
    }
    // CancelPress 会清空按下快照：路径必须先落到局部量
    const std::wstring path = owner_.pressed_file_;
    if (path.empty()) {
        return false;
    }
    if (owner_.file_status_.Peek(path) == FileStatusCache::State::Missing) {
        owner_.feedback_.ShowToast(L"源文件已失效", false);
        owner_.input_.CancelPress();
        owner_.Refresh();
        return true;
    }
    owner_.input_.CancelPress();
    // 滚动惯性会把列表从指针下滑走，拖拽锚点必须冻结在当前行
    owner_.scroll_velocity_ = 0.0f;
    DragOutResult result = DragOutResult::Cancelled;
    bool source_delete_required = false;
    {
        DragOutFlagGuard guard(owner_.drag_out_active_);
        // 进入 OLE 模态循环前先停表：拖放期间帧循环不得步进主题/呈现并触发渲染，
        // 收尾的 Refresh/StartFrames 会恢复推进并补结算延迟的令牌变更
        owner_.StopFrames();
        owner_.hover_id_ = -1;
        owner_.hover_row_ = -1;
        owner_.hover_.Set(-1);
        DragOutSession session({path});
        // 拖拽影像只读缓存像素：界面线程的任何同步外壳取图都会冻结拖出起点。
        // 未命中时离屏合成占位影像（真实图标通常已由暂存页提取就绪），
        // 同时补发一次后台提取，下一次拖出即命中真实图标
        const int icon_size = owner_.geometry_.FileIconPixelSize();
        const std::wstring icon_key = IconKey(path, L"", icon_size);
        ImageRef icon = owner_.icons_.Peek(icon_key);
        const bool folder = owner_.file_status_.Peek(path) == FileStatusCache::State::Folder;
        if (!icon && owner_.actions_.ensure_file_icon) {
            owner_.actions_.ensure_file_icon(path, icon_size);
        }
        // 文件名文字与暂存格同源：显示完整文件名与后缀
        const drag_image::DragGhost ghost = drag_image::ComposeFileDragImage(
            owner_.graphics_, icon, island_draw::FileDisplayName(path), folder, icon_size);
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
    owner_.state_machine_.ApplyDeferredPresentation();
    if (owner_.state_machine_.IsSurfaceActive()) {
        if (owner_.theme_apply_deferred_) {
            // 延迟令牌在模态循环外一次应用，不启动额外动画与帧。
            owner_.content_controller_.ApplyRoleTokens(false);
        }
        owner_.Refresh();
        // 拖拽期间帧循环已停止：收尾即恢复，待呈现的提示与悬停过渡立即接管
        owner_.StartFrames();
        owner_.signal_presenter_.PumpSignal(AnimationClockSeconds());
    }
    // finalize_move 始终提交：数据去留与界面活跃度解耦
    if (result == DragOutResult::Move && owner_.actions_.finalize_move) {
        // 目标已声明移动：原数据确认与外壳删除全部在工作线程收尾，
        // 条目在确认不在原处后才移除，界面此刻立即恢复响应
        owner_.actions_.finalize_move(path, source_delete_required);
    } else if (result == DragOutResult::Failed) {
        owner_.feedback_.ShowToast(L"未能确认拖出结果", false);
    }
    // 拖拽期间本窗口收不到移动消息，返回后必须按真实指针重新采样式悬停
    owner_.ResetMouseTracking();
    if (owner_.state_machine_.IsSurfaceActive() && owner_.presence() == IslandWindow::Presence::Shown &&
        owner_.state_ == IslandState::Expanded) {
        POINT cursor{};
        GetCursorPos(&cursor);
        ScreenToClient(owner_.hwnd(), &cursor);
        RECT client{};
        GetClientRect(owner_.hwnd(), &client);
        const float unit = static_cast<float>(owner_.dpi());
        owner_.cursor_x_ = static_cast<float>(cursor.x) * 96.0f / unit;
        owner_.cursor_y_ = static_cast<float>(cursor.y) * 96.0f / unit;
        owner_.cursor_inside_ =
            cursor.x >= 0 && cursor.y >= 0 && cursor.x < client.right && cursor.y < client.bottom;
        if (owner_.cursor_inside_) {
            owner_.input_.UpdateCursorHover(owner_.cursor_x_, owner_.cursor_y_);
        }
    } else {
        owner_.cursor_inside_ = false;
    }
    owner_.idle_from_ = AnimationClockSeconds();
    if (owner_.actions_.drag_out_finished) {
        owner_.actions_.drag_out_finished();
    }
    return true;
}

void IslandDropController::NotifyMoveFinalized(bool moved) {
    // 条目去留由应用层按确认结果决定：这里只负责结果反馈与列表收敛
    owner_.feedback_.ShowToast(moved ? L"已移出" : L"未能确认拖出结果", moved);
    owner_.content_controller_.OnStagingChanged();
}

void IslandDropController::EnsureDropTarget() {
    if (owner_.drop_registered_ || owner_.hwnd() == nullptr) {
        return;
    }
    owner_.drop_target_ = new IslandDropTarget(*this, owner_);
    if (SUCCEEDED(RegisterDragDrop(owner_.hwnd(), owner_.drop_target_))) {
        owner_.drop_registered_ = true;
        return;
    }
    Log::Warn("灵动岛拖放注册失败");
    owner_.drop_target_->Detach();
    owner_.drop_target_->Release();
    owner_.drop_target_ = nullptr;
}

void IslandDropController::ReleaseDropTarget() {
    if (owner_.drop_registered_ && owner_.hwnd() != nullptr) {
        RevokeDragDrop(owner_.hwnd());
    }
    owner_.drop_registered_ = false;
    if (owner_.drop_target_ != nullptr) {
        owner_.drop_target_->Detach();
        owner_.drop_target_->Release();
        owner_.drop_target_ = nullptr;
    }
}

void IslandDropController::ExternalDragEnter(std::vector<std::wstring> paths) {
    if (owner_.immersive_suppressed_ || owner_.drag_out_active_) {
        owner_.drop_paths_.clear();
        owner_.drop_active_ = false;
        owner_.drop_acceptable_ = false;
        return;
    }
    owner_.drop_paths_ = std::move(paths);
    owner_.drop_active_ = true;
    owner_.drop_acceptable_ = !owner_.drop_paths_.empty();
    // 这次按下来自拖放源，释放时不能把它当成面板外的关闭点击
    owner_.click_away_.NotifyDragSeen();
    if (!owner_.visible_) {
        owner_.state_machine_.ShowIsland();
    }
    if (owner_.state_ != IslandState::Expanded) {
        owner_.state_machine_.SetState(IslandState::Expanded);
    }
    // 拖放只对暂存页有意义，进入即切页；离开或落下后恢复用户原来的页签
    if (owner_.tab_ != IslandTab::Files) {
        owner_.drag_previous_tab_ = owner_.tab_;
        owner_.drag_tab_switched_ = true;
        owner_.content_controller_.HandleTab(IslandTab::Files);
    }
    owner_.content_controller_.RequestFileIcons();
    owner_.Refresh();
}

void IslandDropController::ExternalDragOver(POINT, bool acceptable) {
    if (owner_.immersive_suppressed_ || owner_.drag_out_active_) {
        return;
    }
    if (owner_.drop_acceptable_ != acceptable || !owner_.drop_active_) {
        owner_.drop_acceptable_ = acceptable;
        owner_.drop_active_ = true;
        owner_.Refresh();
    }
}

void IslandDropController::ExternalDragLeave() {
    if (owner_.immersive_suppressed_ || owner_.drag_out_active_) {
        owner_.drop_active_ = false;
        owner_.drop_acceptable_ = false;
        owner_.drop_paths_.clear();
        return;
    }
    owner_.drop_active_ = false;
    owner_.drop_acceptable_ = false;
    owner_.drop_paths_.clear();
    owner_.drop_controller_.RestoreTabAfterDrag();
    owner_.Refresh();
}

void IslandDropController::ExternalDrop(POINT, bool acceptable) {
    if (owner_.immersive_suppressed_ || owner_.drag_out_active_) {
        owner_.drop_active_ = false;
        owner_.drop_acceptable_ = false;
        owner_.drop_paths_.clear();
        return;
    }
    const std::vector<std::wstring> paths = owner_.drop_paths_;
    owner_.drop_active_ = false;
    owner_.drop_acceptable_ = false;
    owner_.drop_paths_.clear();
    owner_.drop_controller_.RestoreTabAfterDrag();
    owner_.Refresh();
    if (!acceptable || paths.empty() || !owner_.actions_.add_files) {
        return;
    }
    owner_.actions_.add_files(paths);
    owner_.feedback_.ShowToast(L"已暂存 " + std::to_wstring(paths.size()) + L" 个项目", true);
}

void IslandDropController::RestoreTabAfterDrag() {
    if (!owner_.drag_tab_switched_) {
        return;
    }
    owner_.drag_tab_switched_ = false;
    if (owner_.tab_ != IslandTab::Files) {
        // 用户在拖放期间自己切过页：尊重用户选择，不再回退
        return;
    }
    owner_.content_controller_.HandleTab(owner_.drag_previous_tab_);
}

bool IslandDropController::DropActive() const {
    return owner_.drop_active_;
}

}  // namespace gw
