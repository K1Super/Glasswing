#include "platform/storage/index_writer.h"

#include "base/log.h"
#include "platform/storage/store_format.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <utility>

namespace gw {
namespace {

class FileIndexBackend final : public IIndexBackend {
public:
    bool WriteAtomic(const std::wstring& path,
                     const std::vector<std::wstring>& lines) override {
        return store::WriteLines(path, lines);
    }
};

}  // namespace

std::shared_ptr<IIndexBackend> CreateFileIndexBackend() {
    return std::make_shared<FileIndexBackend>();
}

struct IndexWriter::State {
    std::mutex mutex;
    std::condition_variable cv;
    // 写入租约：同一时刻最多一个写者进入“比较版本 → 写盘 → 更新版本”。
    std::timed_mutex lease;
    bool has_pending{false};
    std::uint64_t pending_version{0};
    std::vector<std::wstring> pending_lines;
    bool writing{false};
    std::uint64_t written_version{0};
    std::atomic<bool> read_only{false};
    // MarkReadOnly 无法立即取得租约时挂起，当前写完成后由写者转正。
    std::atomic<bool> pending_readonly{false};
};

IndexWriter::IndexWriter(std::wstring path, std::shared_ptr<IIndexBackend> backend)
    : path_(std::move(path)),
      backend_(backend != nullptr ? std::move(backend) : CreateFileIndexBackend()),
      state_(std::make_shared<State>()) {}

IndexWriter::~IndexWriter() = default;

IndexWriter::QueueResult IndexWriter::Queue(std::uint64_t source_version,
                                            std::vector<std::wstring> lines) {
    if (state_->pending_readonly.load()) {
        // 只读请求已挂起：立即生效，后续快照不再排队
        MarkReadOnly();
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (state_->read_only.load()) {
        return QueueResult::RejectedReadOnly;
    }
    if (source_version <= state_->written_version ||
        (state_->has_pending && source_version <= state_->pending_version)) {
        // 同版本或旧版本：旧快照绝不能覆盖新索引
        return QueueResult::RejectedStale;
    }
    state_->pending_version = source_version;
    state_->pending_lines = std::move(lines);
    state_->has_pending = true;
    state_->cv.notify_all();
    return QueueResult::Accepted;
}

IndexWriter::FlushResult IndexWriter::Flush(unsigned timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    bool first = true;
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (state_->read_only.load()) {
                return FlushResult::ReadOnly;
            }
            if (!state_->has_pending && !state_->writing) {
                return FlushResult::Durable;
            }
            if (!first && std::chrono::steady_clock::now() >= deadline) {
                return FlushResult::Abandoned;
            }
        }
        first = false;

        std::unique_lock<std::timed_mutex> lease(state_->lease, std::defer_lock);
        if (!lease.try_lock_for(std::chrono::milliseconds(kLeaseWaitMs))) {
            // 另一个写者占用租约：在剩余预算内等待一次状态变化
            std::unique_lock<std::mutex> lock(state_->mutex);
            state_->cv.wait_until(lock, std::min(
                                            deadline,
                                            std::chrono::steady_clock::now() +
                                                std::chrono::milliseconds(kLeaseWaitMs)));
            continue;
        }

        std::uint64_t version = 0;
        std::vector<std::wstring> lines;
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (state_->read_only.load()) {
                return FlushResult::ReadOnly;
            }
            if (!state_->has_pending) {
                return FlushResult::Durable;
            }
            version = state_->pending_version;
            lines = std::move(state_->pending_lines);
            state_->pending_lines.clear();
            state_->has_pending = false;
            state_->writing = true;
        }

        bool written = false;
        try {
            written = backend_ != nullptr && backend_->WriteAtomic(path_, lines);
        } catch (...) {
            written = false;
        }
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (written) {
                state_->written_version = std::max(state_->written_version, version);
            } else if (!state_->has_pending || state_->pending_version < version) {
                // 写失败保留快照供下一次 Flush 重试；更新的快照优先
                state_->pending_version = version;
                state_->pending_lines = std::move(lines);
                state_->has_pending = true;
            }
            state_->writing = false;
            if (state_->pending_readonly.exchange(false)) {
                state_->read_only.store(true);
            }
            state_->cv.notify_all();
        }
        if (!written) {
            return FlushResult::Abandoned;
        }
    }
}

void IndexWriter::MarkReadOnly() {
    std::unique_lock<std::timed_mutex> lease(state_->lease, std::defer_lock);
    if (lease.try_lock()) {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->read_only.store(true);
        state_->cv.notify_all();
        return;
    }
    // 有写者在途：挂起标记，当前写完成后由写者转正
    state_->pending_readonly.store(true);
}

std::uint64_t IndexWriter::last_written_version() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->written_version;
}

bool IndexWriter::readonly() const {
    return state_->read_only.load();
}

}  // namespace gw
