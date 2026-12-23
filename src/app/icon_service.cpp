#include "app/icon_service.h"

#include "app/app.h"
#include "app/app_constants.h"
#include "base/bounded_map.h"
#include "base/messages.h"
#include "platform/runtime/async_job.h"
#include "platform/runtime/notify_target.h"
#include "platform/shell/shell_icon.h"
#include "ui/island/island_window.h"

#include <cstddef>

namespace gw {

namespace {
// 图标尝试冷却表上限：文件路径集合无界，长时运行必须淘汰最旧记录。
constexpr std::size_t kIconAttemptCapacity = 512;
}  // namespace

IconService::IconService(AppHostServices& services) : services_(services) {}

IconService::~IconService() = default;

void IconService::CreateJob(HWND host) {
    auto target = std::make_shared<NotifyTarget>();
    target->Bind(host, NotifyTarget::NextGeneration());
    auto notify = target;
    icon_job_ = std::make_unique<AsyncJob>([notify]() {
        notify->Post(msg::kImagesReady, 0, 0, notify->generation());
    });
    icon_target_ = std::move(target);
}

bool IconService::ShouldAttemptIcon(const std::wstring& key) {
    const uint64_t now = GetTickCount64();
    const auto found = icon_attempts_.find(key);
    if (found != icon_attempts_.end() && now - found->second < kIconRetryCooldownMs) {
        return false;
    }
    icon_attempts_[key] = now;
    TrimBoundedMap(&icon_attempts_, kIconAttemptCapacity,
                   [](std::uint64_t stamp) { return stamp; });
    return true;
}

void IconService::PreloadPinnedIcons() {
    if (!icon_job_ || !*services_.host) {
        return;
    }
    for (const auto& item : services_.pinned().items()) {
        const std::wstring key = IconKey(item.target, item.aumid, 96);
        if (services_.icons->Peek(key) || pending_icons_.find(key) != pending_icons_.end()) {
            continue;
        }
        if (!ShouldAttemptIcon(key)) {
            continue;
        }
        pending_icons_.insert(key);
        const std::wstring source = item.target;
        const std::wstring aumid = item.aumid;
        auto icons = services_.icons;
        const auto token = icon_job_->token();
        if (!icon_job_->SubmitCommand([icons, key, source, aumid, token]() {
                if (token->readonly.load()) {
                    return;
                }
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
    if (services_.icons->Peek(key) || pending_icons_.find(key) != pending_icons_.end()) {
        return;
    }
    if (!ShouldAttemptIcon(key)) {
        return;
    }
    pending_icons_.insert(key);
    auto icons = services_.icons;
    const auto token = icon_job_->token();
    if (!icon_job_->SubmitCommand([icons, key, path, size, token]() {
            if (token->readonly.load()) {
                return;
            }
            icons->Ensure(key, path, L"", size);
        })) {
        pending_icons_.erase(key);
    }
}

void IconService::OnImagesReady() {
    pending_icons_.clear();
    PreloadPinnedIcons();
    services_.rebuild_dock();
    if (services_.island) {
        services_.island->OnImagesReady();
    }
}

void IconService::RequestStop() {
    if (icon_target_) {
        icon_target_->Revoke();
    }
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
    icon_target_.reset();
}

}  // namespace gw
