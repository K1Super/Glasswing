#include "platform/dragdrop/drop_files.h"

#include <windows.h>
#include <shlobj.h>

#include <cstring>

namespace gw {
namespace {

// 尾随分隔符裁剪：根（"C:\"）与 UNC 共享根（"\\server\share\"）保留，
// 扩展前缀路径（\\?\ / \\.\）任何裁剪都可能产生非法路径，原样透传。
std::wstring TrimTrailingSeparator(const std::wstring& path) {
    if (path.empty()) {
        return path;
    }
    if (path.rfind(L"\\\\?\\", 0) == 0 || path.rfind(L"\\\\.\\", 0) == 0) {
        return path;
    }
    const wchar_t last = path.back();
    if (last != L'\\' && last != L'/') {
        return path;
    }
    if (path.size() <= 3) {
        // 盘符根（"C:\"）
        return path;
    }
    if (path.rfind(L"\\\\", 0) == 0) {
        // UNC：\\server\share\ 是共享根，不能再裁剪
        const size_t server_end = path.find(L'\\', 2);
        if (server_end != std::wstring::npos) {
            const size_t share_end = path.find(L'\\', server_end + 1);
            if (share_end == std::wstring::npos || share_end + 1 == path.size()) {
                return path;
            }
        }
    }
    std::wstring trimmed = path;
    while (!trimmed.empty() &&
           (trimmed.back() == L'\\' || trimmed.back() == L'/')) {
        trimmed.pop_back();
    }
    if (trimmed.empty() || (trimmed.size() == 2 && trimmed[1] == L':')) {
        return path;
    }
    return trimmed;
}

}  // namespace

bool BuildDropFilesBuffer(const std::vector<std::wstring>& files,
                          std::vector<std::uint8_t>* out) {
    if (out == nullptr) {
        return false;
    }
    std::vector<std::wstring> normalized;
    normalized.reserve(files.size());
    for (const auto& file : files) {
        if (file.empty()) {
            continue;
        }
        normalized.push_back(TrimTrailingSeparator(file));
    }
    if (normalized.empty()) {
        return false;
    }
    size_t characters = 1;
    for (const auto& file : normalized) {
        characters += file.size() + 1;
    }
    const size_t header = sizeof(DROPFILES);
    out->assign(header + characters * sizeof(wchar_t), 0);
    auto* drop = reinterpret_cast<DROPFILES*>(out->data());
    drop->pFiles = static_cast<DWORD>(header);
    drop->pt = POINT{0, 0};
    drop->fNC = FALSE;
    drop->fWide = TRUE;
    wchar_t* target = reinterpret_cast<wchar_t*>(out->data() + header);
    for (const auto& file : normalized) {
        std::memcpy(target, file.c_str(), (file.size() + 1) * sizeof(wchar_t));
        target += file.size() + 1;
    }
    return true;
}

}  // namespace gw
