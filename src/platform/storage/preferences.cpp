#include "platform/storage/preferences.h"

#include "platform/storage/store_format.h"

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
    const auto read = store::ReadLines(path);
    if (read.status != store::ReadStatus::Ok) {
        return read.status;
    }
    for (const auto& line : read.lines) {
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
            if (value == L"glass" || value == L"frost" || value == L"adaptive" ||
                value == L"reflection") {
                appearance = value;
            }
        }
    }
    return store::ReadStatus::Ok;
}

bool Preferences::Save(const std::wstring& path) const {
    return store::WriteLines(path, Serialize());
}

std::vector<std::wstring> Preferences::Serialize() const {
    std::vector<std::wstring> lines;
    lines.push_back(L"glasswing.preferences/1");
    lines.push_back(std::wstring(L"dock_visible=") + (dock_visible ? L"1" : L"0"));
    lines.push_back(std::wstring(L"island_visible=") + (island_visible ? L"1" : L"0"));
    lines.push_back(std::wstring(L"appearance=") + appearance);
    return lines;
}

}  // namespace gw
