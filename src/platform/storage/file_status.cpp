#include "platform/storage/file_status.h"

#include "base/bounded_map.h"
#include "base/messages.h"
#include "platform/runtime/async_job.h"
#include "platform/runtime/notify_target.h"

#include <cstddef>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace gw {

struct FileStatusCache::Impl {
    struct Entry {
        State state{State::Unknown};
        uint64_t checked_at{0};
    };

    mutable std::mutex mutex;
    std::unordered_map<std::wstring, Entry> states;
    std::unordered_set<std::wstring> pending;
    std::unique_ptr<AsyncJob> job{std::make_unique<AsyncJob>()};
    // 后台探测只持有通知目标：窗口重建后残留结果不会送达旧句柄
    std::shared_ptr<NotifyTarget> target{std::make_shared<NotifyTarget>()};
};

namespace {

// 状态最多缓存 5 秒：外部删除或移动文件后，界面会在下一次请求时自动刷新
constexpr uint64_t kStateTtlMs = 5000;
// 状态表上限：暂存路径集合由用户决定，长时运行必须淘汰最旧探测记录
constexpr std::size_t kMaxStates = 2048;

}  // namespace

FileStatusCache::FileStatusCache() : impl_(std::make_shared<Impl>()) {}

FileStatusCache::~FileStatusCache() {
    Stop();
}

void FileStatusCache::SetNotifyWindow(HWND window) {
    impl_->target->Bind(window, NotifyTarget::NextGeneration());
}

FileStatusCache::State FileStatusCache::Peek(const std::wstring& path) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const auto found = impl_->states.find(path);
    return found != impl_->states.end() ? found->second.state : State::Unknown;
}

FileStatusCache::State FileStatusCache::Query(const std::wstring& path) {
    if (path.empty()) {
        return State::Missing;
    }
    const uint64_t now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        const auto found = impl_->states.find(path);
        if (found != impl_->states.end() && now - found->second.checked_at < kStateTtlMs) {
            return found->second.state;
        }
        if (!impl_->pending.insert(path).second) {
            return found != impl_->states.end() ? found->second.state : State::Unknown;
        }
    }
    auto impl = impl_;
    auto target = impl->target;
    const std::wstring probe = path;
    if (!impl->job->SubmitCommand([impl, target, probe]() {
            State next = State::Missing;
            DWORD attributes = GetFileAttributesW(probe.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES) {
                next = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? State::Folder
                                                                    : State::File;
            }
            {
                std::lock_guard<std::mutex> lock(impl->mutex);
                impl->states[probe] = Impl::Entry{next, GetTickCount64()};
                TrimBoundedMap(&impl->states, kMaxStates,
                               [](const Impl::Entry& entry) { return entry.checked_at; });
                impl->pending.erase(probe);
            }
            target->Post(msg::kFileStatusReady, 0, 0, target->generation());
        })) {
        // 队列已满：撤销占位，后续查询会重新排队
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->pending.erase(path);
        return State::Unknown;
    }
    return State::Unknown;
}

void FileStatusCache::Forget(const std::wstring& path) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->states.erase(path);
    impl_->pending.erase(path);
}

void FileStatusCache::Stop() {
    if (!impl_) {
        return;
    }
    RequestStop();
    WaitStopped(2000);
}

void FileStatusCache::RequestStop() {
    if (impl_) {
        impl_->target->Revoke();
        if (impl_->job) {
            impl_->job->RequestStop();
        }
    }
}

void FileStatusCache::WaitStopped(unsigned timeout_ms) {
    if (impl_ && impl_->job) {
        impl_->job->JoinFor(timeout_ms);
    }
}

}  // namespace gw
