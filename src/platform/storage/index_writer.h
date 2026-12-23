#pragma once

// 索引写入契约：版本单调 + 写入租约 + 可测后端。
// - Queue 只登记最新快照，是否落后由版本判定；同版本或旧版本一律拒绝。
// - Flush 在租约内完成“比较版本 → 原子写入 → 更新版本”；
//   排队与在途写入都结束才算 Durable，超时返回 Abandoned。
// - MarkReadOnly 与租约同锁：无法立即取得租约时挂起，当前写完成后生效。
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace gw {

// 索引写入后端：默认实现使用存储层的原子写入，测试注入 spy/故障后端。
class IIndexBackend {
public:
    virtual ~IIndexBackend() = default;
    virtual bool WriteAtomic(const std::wstring& path,
                             const std::vector<std::wstring>& lines) = 0;
};

std::shared_ptr<IIndexBackend> CreateFileIndexBackend();

class IndexWriter {
public:
    enum class QueueResult { Accepted, RejectedReadOnly, RejectedStale };
    enum class FlushResult { Durable, Abandoned, ReadOnly };

    // 租约等待预算：其它写者占用时最多等待这么久，随后放弃本次写入。
    static constexpr unsigned kLeaseWaitMs = 50;
    static constexpr unsigned kDefaultFlushTimeoutMs = 500;

    IndexWriter(std::wstring path, std::shared_ptr<IIndexBackend> backend);
    ~IndexWriter();

    IndexWriter(const IndexWriter&) = delete;
    IndexWriter& operator=(const IndexWriter&) = delete;

    // 版本与快照在同一临界区登记：来源必须先取版本再序列化。
    QueueResult Queue(std::uint64_t source_version, std::vector<std::wstring> lines);
    FlushResult Flush(unsigned timeout_ms = kDefaultFlushTimeoutMs);
    void MarkReadOnly();
    std::uint64_t last_written_version() const;
    bool readonly() const;

private:
    struct State;

    std::wstring path_;
    std::shared_ptr<IIndexBackend> backend_;
    std::shared_ptr<State> state_;
};

}  // namespace gw
