// 灵动岛拖放职责：把 OLE 拖放协议翻译成窗口语义。
// 路径解析与可接受判定在平台层，落盘动作由应用层注入。
#include "ui/island/island_window.h"

#include "platform/drop_paths.h"
#include "platform/log.h"

#include <oleidl.h>

#include <atomic>

namespace gw {

// OLE 拖放目标只负责把系统拖放协议翻译成窗口语义，
// 路径过滤、可接受判定与落盘动作都由窗口层统一处理。
class IslandDropTarget : public IDropTarget {
public:
    explicit IslandDropTarget(IslandWindow* owner) : owner_(owner) {}

    void Detach() { owner_ = nullptr; }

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
        if (owner_ != nullptr && acceptable_) {
            owner_->ExternalDragEnter(paths_);
            owner_->ExternalDragOver(POINT{point.x, point.y}, true);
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
        if (owner_ != nullptr && acceptable_) {
            owner_->ExternalDragOver(POINT{point.x, point.y}, true);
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
        if (owner_ != nullptr) {
            owner_->ExternalDragLeave();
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
        if (owner_ != nullptr) {
            owner_->ExternalDrop(POINT{point.x, point.y}, acceptable_);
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
        if (owner_ != nullptr &&
            (owner_->drag_out_active_ || owner_->immersive_suppressed_ ||
             (!entering && !owner_->drop_active_))) {
            paths_.clear();
            acceptable_ = false;
            return true;
        }
        return false;
    }

    std::atomic<ULONG> references_{1};
    IslandWindow* owner_{nullptr};
    std::vector<std::wstring> paths_;
    bool acceptable_{false};
};

void IslandWindow::EnsureDropTarget() {
    if (drop_registered_ || hwnd() == nullptr) {
        return;
    }
    drop_target_ = new IslandDropTarget(this);
    if (SUCCEEDED(RegisterDragDrop(hwnd(), drop_target_))) {
        drop_registered_ = true;
        return;
    }
    Log::Warn("灵动岛拖放注册失败");
    drop_target_->Detach();
    drop_target_->Release();
    drop_target_ = nullptr;
}

void IslandWindow::ReleaseDropTarget() {
    if (drop_registered_ && hwnd() != nullptr) {
        RevokeDragDrop(hwnd());
    }
    drop_registered_ = false;
    if (drop_target_ != nullptr) {
        drop_target_->Detach();
        drop_target_->Release();
        drop_target_ = nullptr;
    }
}

void IslandWindow::ExternalDragEnter(std::vector<std::wstring> paths) {
    if (immersive_suppressed_ || drag_out_active_) {
        drop_paths_.clear();
        drop_active_ = false;
        drop_acceptable_ = false;
        return;
    }
    drop_paths_ = std::move(paths);
    drop_active_ = true;
    drop_acceptable_ = !drop_paths_.empty();
    // 这次按下来自拖放源，释放时不能把它当成面板外的关闭点击
    click_away_drag_seen_ = true;
    if (!visible_) {
        ShowIsland();
    }
    if (state_ != IslandState::Expanded) {
        SetState(IslandState::Expanded);
    }
    // 拖放只对暂存页有意义，进入即切页；离开或落下后恢复用户原来的页签
    if (tab_ != IslandTab::Files) {
        drag_previous_tab_ = tab_;
        drag_tab_switched_ = true;
        HandleTab(IslandTab::Files);
    }
    RequestFileIcons();
    Refresh();
}

void IslandWindow::ExternalDragOver(POINT, bool acceptable) {
    if (immersive_suppressed_ || drag_out_active_) {
        return;
    }
    if (drop_acceptable_ != acceptable || !drop_active_) {
        drop_acceptable_ = acceptable;
        drop_active_ = true;
        Refresh();
    }
}

void IslandWindow::ExternalDragLeave() {
    if (immersive_suppressed_ || drag_out_active_) {
        drop_active_ = false;
        drop_acceptable_ = false;
        drop_paths_.clear();
        return;
    }
    drop_active_ = false;
    drop_acceptable_ = false;
    drop_paths_.clear();
    RestoreTabAfterDrag();
    Refresh();
}

void IslandWindow::ExternalDrop(POINT, bool acceptable) {
    if (immersive_suppressed_ || drag_out_active_) {
        drop_active_ = false;
        drop_acceptable_ = false;
        drop_paths_.clear();
        return;
    }
    const std::vector<std::wstring> paths = drop_paths_;
    drop_active_ = false;
    drop_acceptable_ = false;
    drop_paths_.clear();
    RestoreTabAfterDrag();
    Refresh();
    if (!acceptable || paths.empty() || !actions_.add_files) {
        return;
    }
    actions_.add_files(paths);
    ShowToast(L"已暂存 " + std::to_wstring(paths.size()) + L" 个项目", true);
}

void IslandWindow::RestoreTabAfterDrag() {
    if (!drag_tab_switched_) {
        return;
    }
    drag_tab_switched_ = false;
    if (tab_ != IslandTab::Files) {
        // 用户在拖放期间自己切过页：尊重用户选择，不再回退
        return;
    }
    HandleTab(drag_previous_tab_);
}

}  // namespace gw
