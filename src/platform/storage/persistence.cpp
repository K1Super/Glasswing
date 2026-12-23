#include "platform/storage/persistence.h"

#include "platform/runtime/async_job.h"
#include "base/log.h"
#include "platform/storage/store_format.h"
#include "base/win_util.h"

#include <iterator>
#include <map>
#include <mutex>
#include <utility>

namespace gw {

struct Persistence::Impl {
    std::mutex mutex;
    std::map<std::wstring, std::vector<std::wstring>> pending;
    bool pumping{false};
    std::unique_ptr<AsyncJob> job{std::make_unique<AsyncJob>()};

    void Pump() {
        for (;;) {
            std::vector<std::pair<std::wstring, std::vector<std::wstring>>> batch;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (pending.empty()) {
                    pumping = false;
                    return;
                }
                batch.assign(std::make_move_iterator(pending.begin()),
                             std::make_move_iterator(pending.end()));
                pending.clear();
            }
            for (auto& item : batch) {
                try {
                    if (!store::WriteLines(item.first, item.second)) {
                        Log::Warn("异步持久化写入失败: " + WideToUtf8(item.first));
                    }
                } catch (...) {
                    Log::Warn("异步持久化写入异常: " + WideToUtf8(item.first));
                }
            }
        }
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
    impl->job->SubmitRefresh([impl]() { impl->Pump(); });
}

void Persistence::Flush() {
    // 线程未在预算内退出时不再由当前线程补写：两个写者共用同一目标文件时，
    // 后到的一次替换会覆盖前一次的完整结果。宁可放弃最后一小批未落盘内容。
    if (!impl_->job->CancelAndJoin()) {
        Log::Warn("持久化线程未在预算内退出，跳过同步写入避免双写");
        return;
    }
    impl_->Pump();
}

}  // namespace gw
