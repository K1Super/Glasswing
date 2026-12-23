#include "platform/storage/staging_store.h"

#include "platform/storage/store_format.h"

#include <algorithm>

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
    const auto read = store::ReadLines(path);
    if (read.status != store::ReadStatus::Ok) {
        return read.status;
    }
    if (read.lines.front() != kHeader) {
        return store::ReadStatus::Malformed;
    }
    for (size_t i = 1; i < read.lines.size(); ++i) {
        const std::wstring& line = read.lines[i];
        if (line.size() < 6 || line.compare(0, 5, L"item\t") != 0) {
            continue;
        }
        std::wstring value = store::UnescapeField(line.substr(5));
        if (!value.empty()) {
            Add(value);
        }
    }
    return store::ReadStatus::Ok;
}

bool StagingStore::Save() const {
    if (path_.empty()) {
        return false;
    }
    return store::WriteLines(path_, Serialize());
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

bool StagingStore::Add(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    const auto found = std::find_if(items_.begin(), items_.end(),
                                    [&](const std::wstring& item) { return SamePath(item, path); });
    if (found != items_.end()) {
        return false;
    }
    items_.push_back(path);
    return true;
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
