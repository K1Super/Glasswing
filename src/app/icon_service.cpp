#include "app/icon_service.h"

#include "app/app.h"
#include "app/app_constants.h"
#include "base/messages.h"
#include "platform/runtime/async_job.h"
#include "platform/shell/shell_icon.h"
#include "ui/island/island_window.h"

namespace gw {

IconService::IconService(App& owner) : owner_(owner) {}

IconService::~IconService() = default;

void IconService::CreateJob(HWND host) {
    icon_job_ = std::make_unique<AsyncJob>(
        [host]() { PostMessageW(host, msg::kImagesReady, 0, 0); });
}

bool IconService::ShouldAttemptIcon(const std::wstring& key) {
    const uint64_t now = GetTickCount64();
    const auto found = icon_attempts_.find(key);
    if (found != icon_attempts_.end() && now - found->second < kIconRetryCooldownMs) {
        return false;
    }
    icon_attempts_[key] = now;
    return true;
}

void IconService::PreloadPinnedIcons() {
    if (!icon_job_ || !owner_.host_) {
        return;
    }
    for (const auto& item : owner_.Pinned().items()) {
        const std::wstring key = IconKey(item.target, item.aumid, 96);
        if (owner_.icons_->Peek(key) || pending_icons_.find(key) != pending_icons_.end()) {
            continue;
        }
        if (!ShouldAttemptIcon(key)) {
            continue;
        }
        pending_icons_.insert(key);
        const std::wstring source = item.target;
        const std::wstring aumid = item.aumid;
        auto icons = owner_.icons_;
        if (!icon_job_->SubmitCommand([icons, key, source, aumid]() {
                icons->Ensure(key, source, aumid, 96);
            })) {
            pending_icons_.erase(key);
        }
    }
}

void IconService::QueueFileIcon(const std::wstring& path, int size) {
    if (!icon_job_) {
        return;
    }
    const std::wstring key = IconKey(path, L"", size);
    if (owner_.icons_->Peek(key) || pending_icons_.find(key) != pending_icons_.end()) {
        return;
    }
    if (!ShouldAttemptIcon(key)) {
        return;
    }
    pending_icons_.insert(key);
    auto icons = owner_.icons_;
    if (!icon_job_->SubmitCommand([icons, key, path, size]() {
            icons->Ensure(key, path, L"", size);
        })) {
        pending_icons_.erase(key);
    }
}

void IconService::OnImagesReady() {
    pending_icons_.clear();
    PreloadPinnedIcons();
    owner_.RebuildDock();
    if (owner_.island_) {
        owner_.island_->OnImagesReady();
    }
}

void IconService::RequestStop() {
    if (icon_job_) {
        icon_job_->RequestStop();
    }
}

void IconService::JoinFor(unsigned timeout_ms) {
    if (icon_job_) {
        icon_job_->JoinFor(timeout_ms);
    }
}

void IconService::Reset() {
    icon_job_.reset();
}

}  // namespace gw
