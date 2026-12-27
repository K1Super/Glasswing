#include "platform/storage/staging_store.h"

#include "base/log.h"
#include "platform/storage/store_format.h"
#include "platform/storage/store_state.h"

#include <algorithm>
#include <filesystem>

namespace gw {
namespace {

constexpr wchar_t kHeader[] = L"glasswing.staging/1";

bool SamePath(const std::wstring& left, const std::wstring& right) {
    return left.size() == right.size() && _wcsicmp(left.c_str(), right.c_str()) == 0;
}

}  // namespace

store::ReadStatus StagingStore::Load(const std::wstring& path) {
    path_ = path;
    items_.clear();
    const std::wstring root = std::filesystem::path(path).parent_path().wstring();
    const store::StoreLoad load =
        store::LoadStore(root, path, [](const std::vector<std::wstring>& lines) {
            return !lines.empty() && lines.front() == kHeader;
        });
    writable_ = load.writable;
    index_ok_ = load.index_ok;
    if (load.status != store::ReadStatus::Ok) {
        return load.status;
    }
    for (size_t i = 1; i < load.lines.size(); ++i) {
        const std::wstring& line = load.lines[i];
        if (line.size() < 6 || line.compare(0, 5, L"item\t") != 0) {
            continue;
        }
        std::wstring value = store::UnescapeField(line.substr(5));
        if (value.empty()) {
            continue;
        }
        // 既有索引必须完整回读：历史条目允许超过当前上限，
        // 上限只约束新增，避免升级后静默丢弃用户已暂存的路径
        const auto found = std::find_if(items_.begin(), items_.end(),
                                        [&](const std::wstring& item) {
                                            return SamePath(item, value);
                                        });
        if (found == items_.end()) {
            items_.push_back(value);
        }
    }
    return store::ReadStatus::Ok;
}

bool StagingStore::Save() const {
    if (path_.empty()) {
        return false;
    }
    if (!writable_) {
        Log::Error("暂存存储不可写，拒绝保存");
        return false;
    }
    const bool ok = store::WriteLines(path_, Serialize());
    if (ok) {
        index_ok_ = true;
    }
    return ok;
}

std::vector<std::wstring> StagingStore::Serialize() const {
    std::vector<std::wstring> lines;
    lines.reserve(items_.size() + 1);
    lines.emplace_back(kHeader);
    for (const auto& item : items_) {
        lines.push_back(L"item\t" + store::EscapeField(item));
    }
    return lines;
}

StagingAddResult StagingStore::Add(const std::wstring& path) {
    if (path.empty()) {
        return StagingAddResult::Invalid;
    }
    const auto found = std::find_if(items_.begin(), items_.end(),
                                    [&](const std::wstring& item) { return SamePath(item, path); });
    if (found != items_.end()) {
        return StagingAddResult::Duplicate;
    }
    if (full()) {
        return StagingAddResult::Full;
    }
    items_.push_back(path);
    return StagingAddResult::Added;
}

bool StagingStore::Remove(const std::wstring& path) {
    const auto found = std::find_if(items_.begin(), items_.end(),
                                    [&](const std::wstring& item) { return SamePath(item, path); });
    if (found == items_.end()) {
        return false;
    }
    items_.erase(found);
    return true;
}

void StagingStore::Clear() {
    items_.clear();
}

}  // namespace gw
