// 灵动岛拖放职责：OLE 拖入目标与拖出会话。
// 路径解析与可接受判定在平台层，落盘动作由应用层注入。
#include "ui/island/island_drop_controller.h"
#include "ui/core/window/input_policy.h"
#include "ui/island/island_window.h"

#include "platform/dragdrop/drag_source.h"
#include "platform/dragdrop/drop_paths.h"
#include "platform/storage/file_status.h"
#include "platform/storage/staging_store.h"
#include "platform/shell/shell_icon.h"
#include "ui/core/render/drag_image.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/island/island_draw_util.h"
#include "ui/island/island_drop_policy.h"
#include "base/i18n/strings.h"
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
class IslandDropTarget : public IDropTarget, private IslandCollaborator {
public:
    IslandDropTarget(IslandDropController& controller,
                     IslandDomains& domains,
                     IslandHost& host,
                     IslandServices& services,
                     IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers), controller_(controller) {}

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
            (domains_.drop.drag_out_active_ || domains_.presentation.immersive_suppressed_ ||
             (!entering && !controller_.DropActive()))) {
            paths_.clear();
            acceptable_ = false;
            return true;
        }
        return false;
    }

    std::atomic<ULONG> references_{1};
    IslandDropController& controller_;
    bool detached_{false};
    std::vector<std::wstring> paths_;
    bool acceptable_{false};
};

bool IslandDropController::TryBeginDragOut() {
    if (domains_.presentation.immersive_suppressed_ || TouchOrPenInput()) {
        return false;
    }
    // CancelPress 会清空按下快照：路径必须先落到局部量
    const std::wstring path = domains_.gesture.pressed_file_;
    if (path.empty()) {
        return false;
    }
    const StagingDragGate gate =
        ResolveStagingDragGate(services_.file_status.Peek(path));
    if (!gate.allow) {
        if (gate.report_missing) {
            peers_.feedback->ShowToast(i18n::StringId::ToastSourceMissing, false);
        }
        peers_.input->CancelPress();
        host_.Invalidate();
        return true;
    }
    peers_.input->CancelPress();
    // 拖出模态循环期间释放键盘接管：导航键属于拖放目标，不驱动岛内焦点
    input::g_keyboard_capture.store(false, std::memory_order_relaxed);
    // 滚动惯性会把列表从指针下滑走，拖拽锚点必须冻结在当前行
    domains_.content.scroll_velocity_ = 0.0f;
    DragOutResult result = DragOutResult::Cancelled;
    bool source_delete_required = false;
    {
        DragOutFlagGuard guard(domains_.drop.drag_out_active_);
        // 进入 OLE 模态循环前先停表：拖放期间帧循环不得步进主题/呈现并触发渲染，
        // 收尾的 Refresh/StartFrames 会恢复推进并补结算延迟的令牌变更
        host_.StopFrames();
        domains_.gesture.hover_id_ = -1;
        domains_.gesture.hover_row_ = -1;
        domains_.gesture.hover_.Set(-1);
        DragOutSession session({path});
        active_session_ = &session;
        struct SessionGuard {
            DragOutSession** slot;
            ~SessionGuard() { *slot = nullptr; }
        } session_guard{&active_session_};
        // 拖拽影像只读缓存像素：界面线程的任何同步外壳取图都会冻结拖出起点。
        // 未命中时离屏合成占位影像（真实图标通常已由暂存页提取就绪），
        // 同时补发一次后台提取，下一次拖出即命中真实图标
        const int icon_size = peers_.geometry->FileIconPixelSize();
        const std::wstring icon_key = IconKey(path, L"", icon_size);
        ImageRef icon = services_.icons.Peek(icon_key);
        const bool folder = services_.file_status.Peek(path) == FileStatusCache::State::Folder;
        if (!icon && services_.actions->ensure_file_icon) {
            services_.actions->ensure_file_icon(path, icon_size);
        }
        // 文件名文字与暂存格同源：显示完整文件名与后缀
        const drag_image::DragGhost ghost = drag_image::ComposeFileDragImage(
            host_.graphics(), icon, island_draw::FileDisplayName(path), folder, icon_size);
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
    peers_.state_machine->ApplyDeferredPresentation();
    if (peers_.state_machine->IsSurfaceActive()) {
        if (domains_.presentation.theme_apply_deferred_) {
            // 延迟令牌在模态循环外一次应用，不启动额外动画与帧。
            peers_.content_controller->ApplyTokens(false);
        }
        host_.Invalidate();
        // 拖拽期间帧循环已停止：收尾即恢复，待呈现的提示与悬停过渡立即接管
        host_.RequestFrames();
        peers_.signal_presenter->PumpSignal(AnimationClockSeconds());
    }
    // finalize_move 始终提交：数据去留与界面活跃度解耦
    if (result == DragOutResult::Move && services_.actions->finalize_move) {
        // 目标已声明移动：原数据确认与外壳删除全部在工作线程收尾，
        // 条目在确认不在原处后才移除，界面此刻立即恢复响应
        services_.actions->finalize_move(path, source_delete_required);
    } else if (result == DragOutResult::Failed) {
        peers_.feedback->ShowToast(i18n::StringId::ToastDragResultUnknown, false);
    }
    // 拖拽期间本窗口收不到移动消息，返回后必须按真实指针重新采样式悬停
    host_.ResetMouseTracking();
    if (peers_.state_machine->IsSurfaceActive() && host_.interactive() &&
        domains_.presentation.state_ == IslandState::Expanded) {
        POINT cursor{};
        GetCursorPos(&cursor);
        ScreenToClient(host_.window_handle(), &cursor);
        RECT client{};
        GetClientRect(host_.window_handle(), &client);
        // 拖拽期间可能发生 DPI/显示器变化：收尾统一按当前有效 DPI 换算 DIP 命中坐标
        const POINT dip = DipPointFromPixels(cursor, host_.effective_dpi());
        domains_.gesture.cursor_x_ = static_cast<float>(dip.x);
        domains_.gesture.cursor_y_ = static_cast<float>(dip.y);
        domains_.gesture.cursor_inside_ =
            cursor.x >= 0 && cursor.y >= 0 && cursor.x < client.right && cursor.y < client.bottom;
        if (domains_.gesture.cursor_inside_) {
            peers_.input->UpdateCursorHover(domains_.gesture.cursor_x_, domains_.gesture.cursor_y_);
        }
    } else {
        domains_.gesture.cursor_inside_ = false;
    }
    domains_.presentation.idle_from_ = AnimationClockSeconds();
    if (services_.actions->drag_out_finished) {
        services_.actions->drag_out_finished();
    }
    return true;
}

void IslandDropController::NotifyMoveFinalized(bool moved) {
    // 条目去留由应用层按确认结果决定：这里只负责结果反馈与列表收敛
    peers_.feedback->ShowToast(moved ? i18n::StringId::ToastMovedOut
                                     : i18n::StringId::ToastDragResultUnknown,
                               moved);
    peers_.content_controller->OnStagingChanged();
}

void IslandDropController::EnsureDropTarget() {
    if (domains_.drop.drop_registered_ || host_.window_handle() == nullptr) {
        return;
    }
    domains_.drop.drop_target_ =
        new IslandDropTarget(*this, domains_, host_, services_, peers_);
    if (SUCCEEDED(RegisterDragDrop(host_.window_handle(), domains_.drop.drop_target_))) {
        domains_.drop.drop_registered_ = true;
        return;
    }
    Log::Warn("灵动岛拖放注册失败");
    domains_.drop.drop_target_->Detach();
    domains_.drop.drop_target_->Release();
    domains_.drop.drop_target_ = nullptr;
}

void IslandDropController::ReleaseDropTarget() {
    if (domains_.drop.drop_registered_ && host_.window_handle() != nullptr) {
        RevokeDragDrop(host_.window_handle());
    }
    domains_.drop.drop_registered_ = false;
    if (domains_.drop.drop_target_ != nullptr) {
        domains_.drop.drop_target_->Detach();
        domains_.drop.drop_target_->Release();
        domains_.drop.drop_target_ = nullptr;
    }
}

void IslandDropController::ExternalDragEnter(std::vector<std::wstring> paths) {
    if (domains_.presentation.immersive_suppressed_ || domains_.drop.drag_out_active_) {
        domains_.drop.drop_paths_.clear();
        domains_.drop.drop_active_ = false;
        domains_.drop.drop_acceptable_ = false;
        return;
    }
    domains_.drop.drop_paths_ = std::move(paths);
    domains_.drop.drop_active_ = true;
    domains_.drop.drop_acceptable_ = !domains_.drop.drop_paths_.empty();
    // 这次按下来自拖放源，释放时不能把它当成面板外的关闭点击
    peers_.click_away->NotifyDragSeen();
    if (!domains_.presentation.visible_) {
        peers_.state_machine->ShowIsland();
    }
    if (domains_.presentation.state_ != IslandState::Expanded) {
        peers_.state_machine->SetState(IslandState::Expanded);
    }
    // 拖放只对暂存页有意义，进入即切页；离开或落下后恢复用户原来的页签
    if (domains_.content.tab_ != IslandTab::Files) {
        domains_.drop.drag_previous_tab_ = domains_.content.tab_;
        domains_.drop.drag_tab_switched_ = true;
        peers_.content_controller->HandleTab(IslandTab::Files);
    }
    peers_.content_controller->RequestFileIcons();
    host_.Invalidate();
}

void IslandDropController::ExternalDragOver(POINT, bool acceptable) {
    if (domains_.presentation.immersive_suppressed_ || domains_.drop.drag_out_active_) {
        return;
    }
    if (domains_.drop.drop_acceptable_ != acceptable || !domains_.drop.drop_active_) {
        domains_.drop.drop_acceptable_ = acceptable;
        domains_.drop.drop_active_ = true;
        host_.Invalidate();
    }
}

void IslandDropController::ExternalDragLeave() {
    if (domains_.presentation.immersive_suppressed_ || domains_.drop.drag_out_active_) {
        domains_.drop.drop_active_ = false;
        domains_.drop.drop_acceptable_ = false;
        domains_.drop.drop_paths_.clear();
        return;
    }
    domains_.drop.drop_active_ = false;
    domains_.drop.drop_acceptable_ = false;
    domains_.drop.drop_paths_.clear();
    peers_.drop_controller->RestoreTabAfterDrag();
    host_.Invalidate();
}

void IslandDropController::ExternalDrop(POINT, bool acceptable) {
    if (domains_.presentation.immersive_suppressed_ || domains_.drop.drag_out_active_) {
        domains_.drop.drop_active_ = false;
        domains_.drop.drop_acceptable_ = false;
        domains_.drop.drop_paths_.clear();
        return;
    }
    const std::vector<std::wstring> paths = domains_.drop.drop_paths_;
    domains_.drop.drop_active_ = false;
    domains_.drop.drop_acceptable_ = false;
    domains_.drop.drop_paths_.clear();
    peers_.drop_controller->RestoreTabAfterDrag();
    host_.Invalidate();
    if (!acceptable || paths.empty() || !services_.actions->add_files) {
        return;
    }
    // 反馈必须与真实结果一致：按新增、重复、超限三种结果分别提示，
    // 不把重复条目误报成容量已满
    const StagingAddOutcome outcome = services_.actions->add_files(paths);
    if (outcome.added > 0) {
        peers_.feedback->ShowToast(i18n::StringId::ToastStagedFormat,
                                   static_cast<std::size_t>(outcome.added), true);
    } else if (outcome.rejected_full > 0) {
        peers_.feedback->ShowToast(i18n::StringId::ToastStagingFull, kMaxStagingItems, false);
    } else if (outcome.duplicates > 0) {
        peers_.feedback->ShowToast(i18n::StringId::ToastStagingDuplicate, false);
    }
}

void IslandDropController::RestoreTabAfterDrag() {
    if (!domains_.drop.drag_tab_switched_) {
        return;
    }
    domains_.drop.drag_tab_switched_ = false;
    if (domains_.content.tab_ != IslandTab::Files) {
        // 用户在拖放期间自己切过页：尊重用户选择，不再回退
        return;
    }
    peers_.content_controller->HandleTab(domains_.drop.drag_previous_tab_);
}

void IslandDropController::RequestCancelDragOut() {
    if (active_session_ != nullptr) {
        active_session_->Cancel();
    }
}

bool IslandDropController::DropActive() const {
    return domains_.drop.drop_active_;
}

}  // namespace gw
