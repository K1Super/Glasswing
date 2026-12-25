#include "app/icon_service.h"

#include "app/app_constants.h"
#include "base/messages.h"
#include "platform/runtime/async_job.h"
#include "platform/runtime/notify_target.h"
#include "platform/shell/shell_icon.h"
#include "ui/island/island_window.h"

#include <algorithm>

namespace gw {

std::uint64_t IconRetryDelayMs(int failures) {
    if (failures <= 0) {
        return 0;
    }
    std::uint64_t delay = kIconRetryInitialMs;
    for (int attempt = 1; attempt < failures && delay < kIconRetryMaxMs; ++attempt) {
        delay *= 2;
    }
    return std::min(delay, kIconRetryMaxMs);
}

void IconRetryState::OnSucceeded() {
    failures = 0;
    next_due_ms = 0;
}

void IconRetryState::OnExtractionFailed(std::uint64_t now_ms) {
    ++failures;
    next_due_ms = now_ms + IconRetryDelayMs(failures);
}

void IconRetryState::OnDeferred(std::uint64_t now_ms) {
    // 队列背压不是提取失败：不抬高退避次数，只安排下一轮立即重试
    next_due_ms = now_ms;
}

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

void IconService::SyncDockNeeds(const std::vector<IconNeed>& needs) {
    std::map<std::wstring, Tracked> next;
    for (const auto& need : needs) {
        if (need.size <= 0) {
            continue;
        }
        const std::wstring key = IconKey(need.source, need.aumid, need.size);
        const auto found = tracked_.find(key);
        if (found != tracked_.end()) {
            // 保留在途与退避状态：模型重建只是重新声明需求，不是重置重试的理由
            next.emplace(key, std::move(found->second));
            continue;
        }
        Tracked tracked;
        tracked.source = need.source;
        tracked.aumid = need.aumid;
        tracked.size = need.size;
        next.emplace(key, std::move(tracked));
    }
    tracked_.swap(next);
    Pump(GetTickCount64());
}

void IconService::QueueFileIcon(const std::wstring& path, int size) {
    if (!icon_job_ || path.empty() || size <= 0) {
        return;
    }
    const std::wstring key = IconKey(path, L"", size);
    if (services_.icons->Peek(key)) {
        file_tracked_.erase(key);
        return;
    }
    const std::uint64_t now = GetTickCount64();
    Tracked& tracked = file_tracked_[key];
    if (tracked.size <= 0) {
        tracked.source = path;
        tracked.aumid.clear();
        tracked.size = size;
    }
    // 每次请求只刷新活跃时间：提交节奏由退避状态机与轮询结算决定，
    // 调用方在完成回投后立即重复请求不会形成无闸门的入队循环。
    tracked.last_request_ms = now;
    TrimFileNeeds(now);
    PumpNeeds(file_tracked_, now);
}

void IconService::Tick(std::uint64_t now_ms) {
    if (!icon_job_ || (tracked_.empty() && file_tracked_.empty())) {
        return;
    }
    Pump(now_ms);
}

void IconService::Submit(Tracked& tracked, const std::wstring& key, std::uint64_t now_ms) {
    auto attempt = std::make_shared<Attempt>();
    auto icons = services_.icons;
    const auto token = icon_job_->token();
    const std::wstring source = tracked.source;
    const std::wstring aumid = tracked.aumid;
    const int size = tracked.size;
    const bool accepted = icon_job_->SubmitCommand(
        [icons, key, source, aumid, size, token, attempt]() {
            if (token->readonly.load()) {
                attempt->succeeded.store(false);
                attempt->done.store(true);
                return;
            }
            // 失败冷却归退避状态机裁决，缓存不再二次拦截，否则退避到期也拿不到真实结果
            const bool ok = icons->Ensure(key, source, aumid, size, 0) != nullptr;
            attempt->succeeded.store(ok);
            attempt->done.store(true);
        });
    if (!accepted) {
        // 队列满或作业已停止：这是背压而不是提取失败，不进入退避曲线
        tracked.retry.OnDeferred(now_ms);
        return;
    }
    tracked.attempt = std::move(attempt);
}

void IconService::Pump(std::uint64_t now_ms) {
    if (!icon_job_) {
        return;
    }
    TrimFileNeeds(now_ms);
    PumpNeeds(tracked_, now_ms);
    PumpNeeds(file_tracked_, now_ms);
}

void IconService::PumpNeeds(std::map<std::wstring, Tracked>& needs, std::uint64_t now_ms) {
    for (auto it = needs.begin(); it != needs.end();) {
        const std::wstring& key = it->first;
        Tracked& tracked = it->second;
        if (services_.icons->Peek(key)) {
            // 位图已就绪：需求消解，下一次模型重建会直接消费缓存
            it = needs.erase(it);
            continue;
        }
        if (tracked.attempt) {
            // 旧尝试仍在排队或执行：保留在途占位，禁止为同一缓存键再次提交，
            // 否则慢外壳调用下会堆积重复命令并挤占队列。
            if (!tracked.attempt->done.load()) {
                ++it;
                continue;
            }
            const bool succeeded = tracked.attempt->succeeded.load();
            tracked.attempt.reset();
            if (succeeded) {
                // 提取成功但缓存尚未命中（例如刚被容量淘汰）：清零退避，下一轮重新提交
                tracked.retry.OnSucceeded();
            } else {
                // 真实提取失败：只有这条路径抬高指数退避
                tracked.retry.OnExtractionFailed(now_ms);
            }
            ++it;
            continue;
        }
        if (!tracked.retry.Due(now_ms)) {
            ++it;
            continue;
        }
        Submit(tracked, key, now_ms);
        ++it;
    }
}

void IconService::TrimFileNeeds(std::uint64_t now_ms) {
    // 暂存条目被移走后不再收到请求：超期且不在途的记录直接淘汰，
    // 避免历史路径长期占据重试集合。
    for (auto it = file_tracked_.begin(); it != file_tracked_.end();) {
        if (it->second.attempt == nullptr &&
            now_ms - it->second.last_request_ms > kFileIconNeedTtlMs) {
            it = file_tracked_.erase(it);
            continue;
        }
        ++it;
    }
    while (file_tracked_.size() > kFileIconNeedCapacity) {
        const auto oldest = std::min_element(
            file_tracked_.begin(), file_tracked_.end(),
            [](const auto& left, const auto& right) {
                return left.second.last_request_ms < right.second.last_request_ms;
            });
        if (oldest == file_tracked_.end()) {
            break;
        }
        file_tracked_.erase(oldest);
    }
}

void IconService::OnImagesReady() {
    // 完成回投只负责让视口消费新位图；失败需求的重试节奏由 Tick 与退避状态机结算，
    // 不再由本回调触发，避免"完成即重新请求"形成无闸门空转。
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
    tracked_.clear();
    file_tracked_.clear();
}

}  // namespace gw
