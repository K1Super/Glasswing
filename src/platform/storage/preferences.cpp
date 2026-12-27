#include "platform/storage/preferences.h"

#include "base/log.h"
#include "platform/storage/store_format.h"
#include "platform/storage/store_state.h"

#include <filesystem>
#include <string>
#include <vector>

namespace gw {
namespace {

std::wstring Trim(const std::wstring& value) {
    const size_t first = value.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) {
        return {};
    }
    const size_t last = value.find_last_not_of(L" \t\r\n");
    return value.substr(first, last - first + 1);
}

}  // namespace

store::ReadStatus Preferences::Load(const std::wstring& path) {
    const std::wstring root = std::filesystem::path(path).parent_path().wstring();
    const store::StoreLoad load =
        store::LoadStore(root, path, [](const std::vector<std::wstring>& lines) {
            for (const auto& line : lines) {
                if (line.find(L'=') != std::wstring::npos) {
                    return true;
                }
            }
            return false;
        });
    writable_ = load.writable;
    index_ok_ = load.index_ok;
    if (load.status != store::ReadStatus::Ok) {
        return load.status;
    }
    for (const auto& line : load.lines) {
        const size_t equals = line.find(L'=');
        if (equals == std::wstring::npos) {
            continue;
        }
        const std::wstring key = Trim(line.substr(0, equals));
        const std::wstring value = Trim(line.substr(equals + 1));
        if (key == L"dock_visible") {
            dock_visible = value != L"0";
        } else if (key == L"island_visible") {
            island_visible = value != L"0";
        } else if (key == L"appearance") {
            // 只接受已知主题键：损坏或旧值不得覆盖默认主题。
            if (value == L"glass" || value == L"frost" || value == L"prism" ||
                value == L"reflection") {
                appearance = value;
            }
        } else if (key == L"language") {
            // 只接受已知语言键：缺失或未知值保持跟随系统。
            if (value == L"system" || value == L"zh" || value == L"en") {
                language = value;
            }
        }
    }
    return store::ReadStatus::Ok;
}

bool Preferences::Save(const std::wstring& path) const {
    if (!writable_) {
        Log::Error("偏好存储不可写，拒绝保存");
        return false;
    }
    const bool ok = store::WriteLines(path, Serialize());
    if (ok) {
        index_ok_ = true;
    }
    return ok;
}

std::vector<std::wstring> Preferences::Serialize() const {
    std::vector<std::wstring> lines;
    lines.push_back(L"glasswing.preferences/1");
    lines.push_back(std::wstring(L"dock_visible=") + (dock_visible ? L"1" : L"0"));
    lines.push_back(std::wstring(L"island_visible=") + (island_visible ? L"1" : L"0"));
    lines.push_back(std::wstring(L"appearance=") + appearance);
    lines.push_back(std::wstring(L"language=") + language);
    return lines;
}

}  // namespace gw
