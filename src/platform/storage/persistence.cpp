#include "platform/storage/persistence.h"

#include "platform/runtime/async_job.h"
#include "base/log.h"
#include "platform/storage/store_format.h"
#include "base/win_util.h"

#include <atomic>
#include <iterator>
#include <map>
#include <mutex>
#include <utility>

namespace gw {
namespace {

constexpr int kRetryAttempts = 2;
constexpr DWORD kRetryDelayMs = 20;

}  // namespace

struct Persistence::Impl {
    std::mutex mutex;
    std::map<std::wstring, std::vector<std::wstring>> pending;
    bool pumping{false};
    std::atomic<std::uint64_t> failure_count{0};
    std::atomic<bool> dirty{false};
    std::unique_ptr<AsyncJob> job{std::make_unique<AsyncJob>()};

    static bool Write(const std::pair<std::wstring, std::vector<std::wstring>>& item) {
        try {
            if (!store::WriteLines(item.first, item.second)) {
                Log::Warn("异步持久化写入失败: " + WideToUtf8(item.first));
                return false;
            }
        } catch (...) {
            Log::Warn("异步持久化写入异常: " + WideToUtf8(item.first));
            return false;
        }
        return true;
    }

    // 任务闭包只持有共享状态：线程被分离后仍能安全收尾。
    static void Pump(const std::shared_ptr<Impl>& self) {
        // 分离后的线程处于只读终态：不得再写盘，剩余快照直接丢弃
        const std::shared_ptr<WorkerToken> token = self->job->token();
        std::vector<std::pair<std::wstring, std::vector<std::wstring>>> failed;
        for (;;) {
            std::vector<std::pair<std::wstring, std::vector<std::wstring>>> batch;
            {
                std::lock_guard<std::mutex> lock(self->mutex);
                if (self->pending.empty()) {
                    break;
                }
                if (token->readonly.load()) {
                    self->pending.clear();
                    self->pumping = false;
                    return;
                }
                batch.assign(std::make_move_iterator(self->pending.begin()),
                             std::make_move_iterator(self->pending.end()));
                self->pending.clear();
            }
            for (auto& item : batch) {
                if (!Write(item)) {
                    failed.push_back(std::move(item));
                }
            }
        }
        // 预算内重试：短暂占用或瞬时 I/O 故障不应直接丢快照
        for (int attempt = 0; attempt < kRetryAttempts && !failed.empty(); ++attempt) {
            Sleep(kRetryDelayMs);
            std::vector<std::pair<std::wstring, std::vector<std::wstring>>> still_failed;
            for (auto& item : failed) {
                if (!Write(item)) {
                    still_failed.push_back(std::move(item));
                }
            }
            failed.swap(still_failed);
        }
        if (failed.empty()) {
            self->dirty.store(false);
            bool again = false;
            {
                std::lock_guard<std::mutex> lock(self->mutex);
                if (self->pending.empty()) {
                    self->pumping = false;
                } else {
                    // 本轮期间又排入新快照：保持 pumping 并立刻续跑
                    again = true;
                }
            }
            if (again && !token->stop.load() && !token->readonly.load()) {
                self->job->SubmitRefresh([self]() { Pump(self); });
            }
            return;
        }
        {
            std::lock_guard<std::mutex> lock(self->mutex);
            // 回投失败快照：期间已有更新快照时以更新者为准
            for (auto& item : failed) {
                if (self->pending.find(item.first) == self->pending.end()) {
                    self->pending[item.first] = std::move(item.second);
                }
            }
            // 保留待写状态：下一次 Queue 或退出 Flush 会继续尝试
            self->pumping = false;
        }
        const std::uint64_t failures = failed.size();
        self->failure_count.fetch_add(failures);
        self->dirty.store(true);
        Log::Error("持久化写入失败，已置脏等待重试: failures=" +
                   std::to_string(failures));
    }
};

Persistence::Persistence() : impl_(std::make_shared<Impl>()) {}

Persistence::~Persistence() {
    Flush();
}

void Persistence::Queue(const std::wstring& path, std::vector<std::wstring> lines) {
    if (path.empty()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->pending[path] = std::move(lines);
        if (impl_->pumping) {
            return;
        }
        impl_->pumping = true;
    }
    auto impl = impl_;
    // 刷新槽天然去重：同一时刻最多只有一个泵任务在排队
    impl->job->SubmitRefresh([impl]() { Impl::Pump(impl); });
}

void Persistence::Flush() {
    // 线程未在预算内退出时不再由当前线程补写：两个写者共用同一目标文件时，
    // 后到的一次替换会覆盖前一次的完整结果。宁可放弃最后一小批未落盘内容。
    if (!impl_->job->CancelAndJoin()) {
        Log::Warn("持久化线程未在预算内退出，跳过同步写入避免双写");
        return;
    }
    Impl::Pump(impl_);
}

std::uint64_t Persistence::failure_count() const {
    return impl_->failure_count.load();
}

bool Persistence::dirty() const {
    if (impl_->dirty.load()) {
        return true;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return !impl_->pending.empty();
}

}  // namespace gw
