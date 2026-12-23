#include "platform/storage/pinned_store.h"

#include "base/log.h"
#include "platform/shell/app_identity.h"
#include "platform/storage/store_format.h"
#include "platform/storage/store_state.h"

#include <algorithm>
#include <filesystem>

namespace gw {
namespace {

constexpr wchar_t kHeader[] = L"glasswing.pinned/2";
constexpr size_t kFieldCount = 6;

std::vector<std::wstring> Split(const std::wstring& line) {
    std::vector<std::wstring> fields;
    size_t start = 0;
    for (;;) {
        const size_t tab = line.find(L'\t', start);
        if (tab == std::wstring::npos) {
            fields.push_back(line.substr(start));
            break;
        }
        fields.push_back(line.substr(start, tab - start));
        start = tab + 1;
    }
    return fields;
}

bool SameKey(const std::wstring& left, const std::wstring& right) {
    if (left.size() != right.size()) {
        return false;
    }
    return _wcsicmp(left.c_str(), right.c_str()) == 0;
}

}  // namespace

store::ReadStatus PinnedStore::Load(const std::wstring& path) {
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
        const auto fields = Split(load.lines[i]);
        if (fields.size() != kFieldCount || fields[0] != L"item") {
            continue;
        }
        PinnedItem item;
        item.key = store::UnescapeField(fields[1]);
        item.name = store::UnescapeField(fields[2]);
        item.target = store::UnescapeField(fields[3]);
        item.aumid = store::UnescapeField(fields[4]);
        item.exe = store::UnescapeField(fields[5]);
        if (item.key.empty()) {
            continue;
        }
        if (IndexOfIdentity(item) >= 0) {
            continue;
        }
        items_.push_back(std::move(item));
    }
    return store::ReadStatus::Ok;
}

bool PinnedStore::Save() const {
    if (path_.empty()) {
        return false;
    }
    if (!writable_) {
        Log::Error("固定项存储不可写，拒绝保存");
        return false;
    }
    const bool ok = store::WriteLines(path_, Serialize());
    if (ok) {
        index_ok_ = true;
    }
    return ok;
}

std::vector<std::wstring> PinnedStore::Serialize() const {
    std::vector<std::wstring> lines;
    lines.reserve(items_.size() + 1);
    lines.emplace_back(kHeader);
    for (const auto& item : items_) {
        std::wstring line = L"item\t";
        line += store::EscapeField(item.key);
        line.push_back(L'\t');
        line += store::EscapeField(item.name);
        line.push_back(L'\t');
        line += store::EscapeField(item.target);
        line.push_back(L'\t');
        line += store::EscapeField(item.aumid);
        line.push_back(L'\t');
        line += store::EscapeField(item.exe);
        lines.push_back(std::move(line));
    }
    return lines;
}

int PinnedStore::IndexOf(const std::wstring& key) const {
    for (size_t i = 0; i < items_.size(); ++i) {
        if (SameKey(items_[i].key, key)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int PinnedStore::IndexOfIdentity(const PinnedItem& item) const {
    for (size_t i = 0; i < items_.size(); ++i) {
        if (SameKey(items_[i].key, item.key) ||
            SameAppIdentity(items_[i].aumid, items_[i].exe, item.aumid, item.exe)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool PinnedStore::Add(const PinnedItem& item) {
    if (item.key.empty()) {
        return false;
    }
    const int index = IndexOfIdentity(item);
    if (index >= 0) {
        // 已固定：更新展示信息，并移到末尾，让用户看到刚刚拖入的结果。
        items_.erase(items_.begin() + index);
        items_.push_back(item);
        return false;
    }
    items_.push_back(item);
    return true;
}

bool PinnedStore::Insert(const PinnedItem& item, int index) {
    if (item.key.empty()) {
        return false;
    }
    const int existing = IndexOfIdentity(item);
    int target = std::clamp(index, 0, static_cast<int>(items_.size()));
    if (existing >= 0) {
        items_.erase(items_.begin() + existing);
        if (existing < target) {
            --target;
        }
        target = std::clamp(target, 0, static_cast<int>(items_.size()));
        items_.insert(items_.begin() + target, item);
        return false;
    }
    items_.insert(items_.begin() + target, item);
    return true;
}

bool PinnedStore::Remove(const std::wstring& key) {
    const int index = IndexOf(key);
    if (index < 0) {
        return false;
    }
    items_.erase(items_.begin() + index);
    return true;
}

bool PinnedStore::Move(int from, int to) {
    if (from < 0 || to < 0 || from >= static_cast<int>(items_.size()) ||
        to >= static_cast<int>(items_.size()) || from == to) {
        return false;
    }
    PinnedItem item = std::move(items_[static_cast<size_t>(from)]);
    items_.erase(items_.begin() + from);
    items_.insert(items_.begin() + to, std::move(item));
    return true;
}

void PinnedStore::Clear() {
    items_.clear();
}

}  // namespace gw
